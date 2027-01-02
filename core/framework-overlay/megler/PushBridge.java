// Megler: the registration side of the pnsagent (microB) push bridge.
//
// Apps register for Firebase Cloud Messaging through Google Play services' c2dm registration service (microG's
// PushRegisterService). With pnsagent installed (its addon makes /accounts/1000/sysdata/pnsagent/bridge), that
// registration is handed to pnsagent instead: Megler writes requests/<id>.json with the app's package, signing
// certificate SHA-1, version, target SDK and the GCM registration extras, and waits for pnsagent's
// responses/<id>.json (ok, token, unregistered, deleted, error). The answer goes back to the app in the same
// Messenger/ordered-broadcast shape Google Play services use, so microG's client and the app's Firebase code
// continue unchanged.
//
// Without the bridge (pnsagent not installed), MicroG keeps microG's own registration path.
package megler;

import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import android.os.Messenger;
import android.util.Log;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.HashSet;
import java.util.Set;
import org.json.JSONObject;

public final class PushBridge {
    private static final String TAG = "MeglerPushBridge";
    private static final String ROOT = "/accounts/1000/sysdata/pnsagent/bridge";
    private static final String REGISTER = "com.google.android.c2dm.intent.REGISTER";
    private static final String UNREGISTER = "com.google.android.c2dm.intent.UNREGISTER";
    private static final String REGISTRATION = "com.google.android.c2dm.intent.REGISTRATION";
    private static final String SERVICE = "org.microg.gms.gcm.PushRegisterService";
    private static final long WAIT_MS = 28000;
    private static final Object sLock = new Object();
    private static final Set<ServiceConnection> sBound = new HashSet<>();
    private static int sSeq;

    private PushBridge() {}

    static boolean available() {
        return new File(ROOT, "requests").isDirectory();
    }

    static boolean handles(Intent intent) {
        if (intent == null || intent.getAction() == null || !available()) return false;
        String action = intent.getAction();
        return REGISTER.equals(action) || UNREGISTER.equals(action);
    }

    /** MicroG.bind's interception: the registration service's binder is ours. */
    static boolean bind(Context from, Intent intent, ServiceConnection conn) {
        if (!handles(intent)) return false;
        final ComponentName name = new ComponentName(GooglePackages.GMS, SERVICE);
        synchronized (sLock) { sBound.add(conn); }
        if (!REGISTER.equals(intent.getAction())) {
            new Handler(Looper.getMainLooper()).post(() -> conn.onNullBinding(name));
            return true;
        }
        new Handler(Looper.getMainLooper()).post(() -> conn.onServiceConnected(name, sMessenger.getBinder()));
        return true;
    }

    static boolean unbind(ServiceConnection conn) {
        synchronized (sLock) { return sBound.remove(conn); }
    }

    /** MicroG.start's interception: run the registration and reply as PushRegisterService would. */
    static boolean handleStart(Context from, Intent intent) {
        if (!handles(intent)) return false;
        final Bundle extras = intent.getExtras();
        final String pkg = packageOf(from, intent, extras);
        final String sender = senderOf(extras);
        final boolean delete = UNREGISTER.equals(intent.getAction()) || (extras != null && extras.containsKey("delete"));
        final String requestId = requestIdOf(extras != null ? extras.getString("kid") : null);
        Messenger messenger = null;
        try {
            Object m = extras != null ? extras.getParcelable("google.messenger") : null;
            if (m instanceof Messenger) messenger = (Messenger) m;
        } catch (Throwable t) { }
        final Messenger replyTo = messenger;
        final Context ctx = from;
        final Bundle data = extras;
        new Thread(() -> {
            Bundle result = register(ctx, pkg, sender, delete, data, requestId);
            Intent out = new Intent(REGISTRATION);
            out.putExtras(result);
            if (replyTo != null) {
                try {
                    Message msg = Message.obtain();
                    msg.obj = out;
                    replyTo.send(msg);
                    return;
                } catch (Throwable t) { Log.w(TAG, "registration reply by messenger failed: " + t); }
            }
            if (pkg != null && !pkg.isEmpty()) out.setPackage(pkg);
            try { if (ctx != null) ctx.sendOrderedBroadcast(out, null); }
            catch (Throwable t) { Log.w(TAG, "registration reply by broadcast failed: " + t); }
        }, "megler-push-register").start();
        return true;
    }

    private static final Messenger sMessenger = new Messenger(new Handler(Looper.getMainLooper()) {
        @Override public void handleMessage(Message msg) {
            if (msg == null || msg.replyTo == null) return;
            final int what = msg.what, id = msg.arg1;
            final Messenger replyTo = msg.replyTo;
            if (what != 0 && what != 1) return;
            Bundle wrap = msg.getData();
            final Bundle sub = wrap != null ? wrap.getBundle("data") : null;
            final String pkg = wrap != null ? wrap.getString("pkg") : null;
            final boolean oneWay = wrap != null && wrap.getBoolean("oneWay", false);
            if (pkg == null || pkg.isEmpty()) return;
            final String sender = senderOf(sub);
            final boolean delete = sub != null && sub.containsKey("delete");
            final String requestId = requestIdOf(sub != null ? sub.getString("kid") : null);
            final Context app = android.app.Application.meglerGet();
            new Thread(() -> {
                Bundle result = register(app, pkg, sender, delete, sub, requestId);
                try {
                    if (what == 0) {
                        Intent out = new Intent(REGISTRATION);
                        out.putExtras(result);
                        Message reply = Message.obtain();
                        reply.obj = out;
                        replyTo.send(reply);
                    } else {
                        Bundle wrapped = new Bundle();
                        wrapped.putBundle("data", result);
                        Message reply = Message.obtain();
                        reply.what = what;
                        reply.arg1 = id;
                        reply.setData(wrapped);
                        replyTo.send(reply);
                    }
                    if (oneWay) {
                        Bundle ack = new Bundle();
                        ack.putBoolean("ack", true);
                        Message reply = Message.obtain();
                        reply.what = what;
                        reply.arg1 = id;
                        reply.setData(ack);
                        replyTo.send(reply);
                    }
                } catch (Throwable t) { Log.w(TAG, "registration reply failed: " + t); }
            }, "megler-push-register").start();
        }
    });

    private static boolean nameOk(String name) {
        if (name == null || name.isEmpty() || name.charAt(0) == '.' || name.length() > 200) return false;
        for (int k = 0; k < name.length(); k++) {
            char c = name.charAt(k);
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
        }
        return true;
    }

    private static String packageOf(Context from, Intent intent, Bundle extras) {
        try {
            PendingIntent app = intent != null ? (PendingIntent) intent.getParcelableExtra("app") : null;
            if (app == null && extras != null) app = (PendingIntent) extras.getParcelable("app");
            if (app != null) {
                String p = app.getCreatorPackage();
                if (p != null && !p.isEmpty()) return p;
            }
        } catch (Throwable t) { }
        if (from != null) {
            String p = from.getPackageName();
            if (p != null && !p.isEmpty()) return p;
        }
        return "";
    }

    private static String senderOf(Bundle b) {
        if (b == null) return "";
        String s = b.getString("sender");
        if (s == null || s.isEmpty()) s = b.getString("legacy.sender");
        return s == null ? "" : s;
    }

    private static String requestIdOf(String kid) {
        if (kid == null || !kid.startsWith("|")) return null;
        String[] parts = kid.split("\\|");
        return parts.length >= 3 && "ID".equals(parts[1]) ? parts[2] : null;
    }

    private static JSONObject metadata(String pkg) {
        if (!nameOk(pkg)) return null;
        try {
            File f = new File(ROOT + "/apps/" + pkg + ".json");
            if (!f.isFile()) return null;
            return new JSONObject(new String(Files.readAllBytes(f.toPath()), "UTF-8"));
        } catch (Throwable t) { return null; }
    }

    private static String sha1(PackageInfo info) {
        if (info == null) return "";
        try {
            Signature[] sigs = info.signatures;
            if (sigs == null && info.signingInfo != null) sigs = info.signingInfo.getApkContentsSigners();
            if (sigs == null || sigs.length == 0) return "";
            byte[] digest = MessageDigest.getInstance("SHA-1").digest(sigs[0].toByteArray());
            StringBuilder b = new StringBuilder(digest.length * 2);
            for (byte x : digest) b.append(String.format("%02x", x & 0xff));
            return b.toString();
        } catch (Throwable t) { return ""; }
    }

    private static JSONObject extrasOf(Bundle b) {
        JSONObject out = new JSONObject();
        if (b == null) return out;
        for (String key : b.keySet()) {
            if (key == null || key.isEmpty() || "sender".equals(key) || "delete".equals(key) || "app".equals(key)
                || "google.messenger".equals(key) || "messenger2".equals(key)) continue;
            Object v = b.get(key);
            if (!(v instanceof String)) continue;
            String s = (String) v;
            if (s == null || s.isEmpty()) continue;
            try { out.put(key, s); } catch (Throwable t) { }
        }
        return out;
    }

    private static String attach(String message, String requestId) {
        return requestId == null ? message : "|ID|" + requestId + "|" + message;
    }

    private static Bundle error(String message, String requestId) {
        Bundle b = new Bundle();
        b.putString("error", attach(message == null || message.isEmpty() ? "SERVICE_NOT_AVAILABLE" : message, requestId));
        return b;
    }

    private static String nextId() {
        synchronized (sLock) {
            sSeq++;
            return "req-" + android.os.Process.myPid() + "-" + System.currentTimeMillis() + "-" + sSeq;
        }
    }

    private static boolean writeFile(File file, String text) {
        File dir = file.getParentFile();
        if (dir == null || !dir.isDirectory()) return false;
        File tmp = new File(dir, "." + file.getName() + "." + System.nanoTime() + ".tmp");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(text.getBytes("UTF-8"));
        } catch (Throwable t) {
            tmp.delete();
            return false;
        }
        try { Sys.chmod(tmp.getPath(), 0666); } catch (Throwable t) { }
        if (!tmp.renameTo(file)) {
            tmp.delete();
            return false;
        }
        return true;
    }

    private static Bundle register(Context from, String pkg, String sender, boolean delete, Bundle data, String requestId) {
        if (!nameOk(pkg)) return error("invalid package", requestId);
        PackageInfo info = null;
        JSONObject meta = metadata(pkg);
        try {
            if (from != null) info = from.getPackageManager().getPackageInfo(pkg, PackageManager.GET_SIGNATURES | PackageManager.GET_SIGNING_CERTIFICATES);
        } catch (Throwable t) { }
        String cert = sha1(info);
        if (cert.isEmpty() && meta != null) cert = meta.optString("cert", "");
        if ((sender == null || sender.isEmpty()) && meta != null) sender = meta.optString("sender", meta.optString("sender_id", ""));
        JSONObject extras = extrasOf(data);
        int appVersion = info != null ? info.versionCode : 0;
        if (appVersion <= 0 && meta != null) appVersion = meta.optInt("app_version", 0);
        int targetSdk = 0;
        try { if (info != null && info.applicationInfo != null) targetSdk = info.applicationInfo.targetSdkVersion; } catch (Throwable t) { }
        if (targetSdk <= 0 && meta != null) targetSdk = meta.optInt("target_sdk", 0);
        String versionName = info != null && info.versionName != null ? info.versionName : meta != null ? meta.optString("app_version_name", meta.optString("version_name", "")) : "";
        if (!versionName.isEmpty() && !extras.has("app_ver_name")) {
            try { extras.put("app_ver_name", versionName); } catch (Throwable t) { }
        }
        if (sender == null) sender = "";
        if (!delete && (cert.isEmpty() || sender.isEmpty())) {
            Log.w(TAG, "registration for " + pkg + " has no " + (cert.isEmpty() ? "certificate" : "sender"));
            return error("incomplete FCM identity", requestId);
        }
        String id = nextId();
        JSONObject req = new JSONObject();
        try {
            req.put("id", id);
            req.put("package", pkg);
            req.put("cert", cert);
            req.put("sender", sender);
            req.put("app_version", appVersion);
            req.put("target_sdk", targetSdk);
            req.put("info", "");
            req.put("extras", extras);
            req.put("delete", delete);
        } catch (Throwable t) { return error("request encoding failed", requestId); }
        File requestFile = new File(ROOT + "/requests", id + ".json");
        if (!writeFile(requestFile, req.toString() + "\n")) return error("bridge request could not be written", requestId);
        File responseFile = new File(ROOT + "/responses", id + ".json");
        long end = System.currentTimeMillis() + WAIT_MS;
        while (System.currentTimeMillis() < end) {
            if (responseFile.isFile()) {
                try {
                    String text = new String(Files.readAllBytes(responseFile.toPath()), "UTF-8");
                    responseFile.delete();
                    JSONObject r = new JSONObject(text);
                    boolean ok = r.optBoolean("ok", false);
                    String token = r.optString("token", "");
                    String err = r.optString("error", "");
                    if (ok && delete) {
                        Bundle b = new Bundle();
                        b.putString("unregistered", attach(pkg, requestId));
                        return b;
                    }
                    if (ok && !token.isEmpty()) {
                        Bundle b = new Bundle();
                        b.putString("registration_id", attach(token, requestId));
                        return b;
                    }
                    return error(err.isEmpty() ? "SERVICE_NOT_AVAILABLE" : err, requestId);
                } catch (Throwable t) {
                    Log.w(TAG, "registration response could not be read: " + t);
                    responseFile.delete();
                    return error("registration response invalid", requestId);
                }
            }
            try { Thread.sleep(100); } catch (InterruptedException e) { break; }
        }
        return error("SERVICE_NOT_AVAILABLE", requestId);
    }
}
