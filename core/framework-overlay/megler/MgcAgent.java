// Megler: the mgcagent backend for the GmsCore surface Android apps call.
//
// With megler_run_config.gms_backend = "mgcagent", GmsCore is served by the shared mgcagent daemon instead of an APK
// hosted in each app's process (megler.MicroG, which remains the backend for Google's own Play services and legacy
// microG APKs). MicroG keeps the manifest-only metadata and routes the runtime hooks here.
//
// The daemon's transport is not wired yet: this class is the boundary the framework hooks call, with an unavailable
// implementation until mgcagent's contract lands. A test or a later transport installs its own Backend with use().
package megler;

import android.content.ComponentName;
import android.content.ContentProvider;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.IBinder;
import android.util.Log;
import java.util.HashSet;

public final class MgcAgent {
    private MgcAgent() {}

    /** What the framework asks of mgcagent for Google Play services. */
    interface Backend {
        boolean bind(Context from, Intent intent, ServiceConnection conn);
        boolean unbind(ServiceConnection conn);
        ComponentName start(Context from, Intent intent);
        boolean stop(Intent intent);
        ContentProvider provider(String authority, Context from);
        boolean send(Context from, Intent intent);
        boolean sendAsSystem(Intent intent);
        void sendImplicit(Context from, Intent intent);
        boolean bindAsSystem(Intent intent, ServiceConnection conn);
        IBinder bindAsSystemNow(Intent intent, long timeoutMs);
        boolean startActivity(Context from, Intent intent, int request);
    }

    private static final class Unavailable implements Backend {
        private static void say(String what) {
            synchronized (sSaid) {
                if (!sSaid.add(what)) return;
            }
            Log.i("MgcAgent", "backend is not connected yet: " + what);
        }
        @Override public boolean bind(Context from, Intent intent, ServiceConnection conn) { say("bind " + intent); return false; }
        @Override public boolean unbind(ServiceConnection conn) { return false; }
        @Override public ComponentName start(Context from, Intent intent) { say("start " + intent); return null; }
        @Override public boolean stop(Intent intent) { say("stop " + intent); return false; }
        @Override public ContentProvider provider(String authority, Context from) { say("provider " + authority); return null; }
        @Override public boolean send(Context from, Intent intent) { say("send " + intent); return true; }
        @Override public boolean sendAsSystem(Intent intent) { say("sendAsSystem " + intent); return true; }
        @Override public void sendImplicit(Context from, Intent intent) { say("sendImplicit " + intent); }
        @Override public boolean bindAsSystem(Intent intent, ServiceConnection conn) { say("bindAsSystem " + intent); return false; }
        @Override public IBinder bindAsSystemNow(Intent intent, long timeoutMs) { say("bindAsSystemNow " + intent); return null; }
        @Override public boolean startActivity(Context from, Intent intent, int request) { say("startActivity " + intent); return false; }
    }

    private static final HashSet<String> sSaid = new HashSet<>();
    private static volatile Backend sBackend = new Unavailable();

    /** Whether this app runs with the mgcagent backend (megler_run_config.gms_backend). */
    public static boolean active() { return Native.gmsMgcAgent(); }

    /** Install the backend the hooks call; null restores the unavailable one (tests, and the daemon's transport later). */
    static void use(Backend backend) { sBackend = backend == null ? new Unavailable() : backend; }

    static boolean bind(Context from, Intent intent, ServiceConnection conn) { return sBackend.bind(from, intent, conn); }
    static boolean unbind(ServiceConnection conn) { return sBackend.unbind(conn); }
    static ComponentName start(Context from, Intent intent) { return sBackend.start(from, intent); }
    static boolean stop(Intent intent) { return sBackend.stop(intent); }
    static ContentProvider provider(String authority, Context from) { return sBackend.provider(authority, from); }
    static boolean send(Context from, Intent intent) { return sBackend.send(from, intent); }
    static boolean sendAsSystem(Intent intent) { return sBackend.sendAsSystem(intent); }
    static void sendImplicit(Context from, Intent intent) { sBackend.sendImplicit(from, intent); }
    static boolean bindAsSystem(Intent intent, ServiceConnection conn) { return sBackend.bindAsSystem(intent, conn); }
    static IBinder bindAsSystemNow(Intent intent, long timeoutMs) { return sBackend.bindAsSystemNow(intent, timeoutMs); }
    static boolean startActivity(Context from, Intent intent, int request) { return sBackend.startActivity(from, intent, request); }
}
