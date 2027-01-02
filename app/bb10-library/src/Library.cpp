#include "Library.hpp"

#include <bb/cascades/Application>
#include <bb/cascades/ScreenIdleMode>
#include <bb/cascades/Window>
#include <bb/data/JsonDataAccess>
#include <bb/device/DisplayInfo>
#include <bb/system/InvokeManager>
#include <bb/system/InvokeRequest>
#include <bb/system/InvokeTargetReply>
#include <bb/system/SystemDialog>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QTextStream>
#include <QTimer>

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static const char *const SHARED = "/accounts/1000/shared/misc/megler";

static QString shared(const QString &rel) { return QString(SHARED) + "/" + rel; }

static QString appDir() { return QDir::currentPath() + "/app/native"; }

/*
 * What the library tells an app that handed it an APK to install (the player's install_apk: from-apps/<name>.apk, and
 * <name>.apk.name with the name the app gave it): apps/installs/<name>.txt, "<when>\t<what>\t<why>" -- failed, declined
 * -- which the app's installer session reads (megler_run_config.apps_dir). Done is apps.txt having the app (megler-lib.sh).
 */
static QString fromAppsName(const QString &path)
{
    QFile f(path + ".name");
    if (f.open(QIODevice::ReadOnly)) return QString::fromUtf8(f.readAll()).trimmed();
    return QFileInfo(path).fileName();
}

static void installOutcome(const QString &name, const QString &what, const QString &why)
{
    if (name.isEmpty() || name.contains('/')) return;
    QDir().mkpath(shared("apps/installs"));
    QFile f(shared("apps/installs/" + name + ".txt"));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    QString w = why;
    w.replace('\t', ' ').replace('\n', ' ');
    f.write(QString("%1\t%2\t%3\n").arg(QDateTime::currentMSecsSinceEpoch()).arg(what, w).toUtf8());
}

static void removeFromApps(const QString &path)
{
    QProcess::execute("rm", QStringList() << "-rf" << path << path + ".name" << path + ".taken");
}

/* What an app handed over and nobody took in, two days after: Play Store's own update of 74 MB lay there for eight. */
static void forgottenRemoved()
{
    foreach (const QFileInfo &f, QDir(shared("from-apps")).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot))
        if (!f.fileName().endsWith(".name") && f.lastModified().secsTo(QDateTime::currentDateTime()) > 2 * 86400) removeFromApps(f.filePath());
}

/* That Megler runs, for the apps that hand something over (the player's installs.c): a lock on a file, held from the start to the end. (One that is just being replaced may hold it still: asked again.) */
static void sayRunning()
{
    static int held = -1;
    struct flock l;
    int fd;
    if (held >= 0 || (fd = ::open(shared("library/running").toUtf8().constData(), O_RDWR | O_CREAT, 0664)) < 0) return;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &l) == 0) held = fd;
    else ::close(fd);
}

Library::Library(QObject *parent)
    : QObject(parent), m_proc(0), m_homeAll(false), m_updateAll(false), m_otaAtStart(false), m_net(0), m_otaProc(0), m_otaTimer(0), m_otaSize(0), m_otaCame(0), m_otaToCome(0), m_otaPut(-1),
      m_invoke(new bb::system::InvokeManager(this)), m_settleTimer(0), m_settleHad(0), m_freed(0), m_freeFailed(0), m_freeing(false)
{
    for (int i = 0; i < COMPILES; i++) m_compiles[i].process = 0;
    m_afterUpdate = m_afterUpdateOff = false;
    m_compileReady = false;
    m_pushLooked = false;
    m_compileTimer = new QTimer(this);
    connect(m_compileTimer, SIGNAL(timeout()), this, SLOT(compileAgain()));
    m_appsRevision = 0;
    m_restartTimer = new QTimer(this);
    m_restartsTurns = 0;
    connect(m_restartTimer, SIGNAL(timeout()), this, SLOT(onRestart()));
    m_compileWait = new QTimer(this);
    m_compileWait->setSingleShot(true);
    connect(m_compileWait, SIGNAL(timeout()), this, SLOT(compileNext()));
    m_front = false;
    m_otaStopped = false;
    m_otaNotInPlace = false;
    m_frontFor.start();
    m_compileRests = false;
    connect(QCoreApplication::instance(), SIGNAL(fullscreen()), this, SLOT(onFront()));
    connect(QCoreApplication::instance(), SIGNAL(thumbnail()), this, SLOT(onBehind()));
    connect(QCoreApplication::instance(), SIGNAL(invisible()), this, SLOT(onBehind()));
    connect(QCoreApplication::instance(), SIGNAL(aboutToQuit()), this, SLOT(compileLeave()));
    /* An APK opened with Megler from the file manager or the browser's downloads (its invoke target, bar-descriptor.xml). */
    connect(m_invoke, SIGNAL(invoked(const bb::system::InvokeRequest &)), this, SLOT(onInvokedWith(const bb::system::InvokeRequest &)));
    QDir().mkpath(shared("logs"));
    QDir().mkpath(shared("inbox"));
    QDir().mkpath(shared("library"));
    forgottenRemoved();
    log(QString("library: Megler %1 started").arg(version()));
    tellVersion();
    loadStrings();
    reload();
    readForm();
    /* The Android root out of this package where the shared folder's is not this one's, then whatever waits in inbox/. Before all else what an update left half done. */
    if (putInPlaceLeft()) {
        queue("put-in-place", m_putFrom);
    } else {
        queue("android-root", "-");
        queue("bundled", "-");
        queue("inbox", "-");
    }
    handedOver();
    QTimer *handed = new QTimer(this);
    connect(handed, SIGNAL(timeout()), this, SLOT(handedOver()));
    handed->start(5000);
    readFlags();
    /* Megler's strings where the players read their words (permissions.c). */
    QDir().mkpath(shared("strings"));
    foreach (const QString &f, QDir(appDir() + "/assets/strings").entryList(QStringList() << "*.json", QDir::Files)) {
        QFile from(appDir() + "/assets/strings/" + f), to(shared("strings/" + f));
        if (from.open(QIODevice::ReadOnly) && to.open(QIODevice::ReadOnly) && from.readAll() == to.readAll()) continue;
        to.close();
        to.remove();
        from.close();
        from.copy(to.fileName());
    }
    /* Updates asked of GitHub at the start unless Megler's settings say only when asked (as W10M's, hourly at most). */
    m_otaAtStart = setting("megler.ota") != "asked";
}

/*
 * What an unattended run asks of the library (the test kit, tools/kit-bb10, as the W10M shell's diag flags): files in
 * flags/ of the shared folder, each taken away as it is read --
 *   root-check       the root check, its answer in the log
 *   home-all         every app that can run and is not on the home screen made and installed there
 *   update-all       Update All: the apps whose BAR an older Megler made, made again
 *   home-<package>   that app
 *   open-<package>   that app opened, once the library has taken in its inbox
 *   save-logs        the logs saved into Downloads
 */
void Library::readFlags()
{
    QDir flags(shared("flags"));
    foreach (const QString &f, flags.entryList(QDir::Files)) {
        /* (only the library's own: the players' flags -- keep-awake, allow-permissions, gfx-times... -- stay theirs) */
        if (f != "root-check" && f != "home-all" && f != "update-all" && f != "save-logs" && !f.startsWith("home-") && !f.startsWith("open-"))
            continue;
        log("library: flag " + f);
        QFile::remove(flags.filePath(f));
        if (f == "root-check") queue("root-check", "-");
        else if (f == "home-all") m_homeAll = true;
        else if (f == "update-all") m_updateAll = true;
        else if (f.startsWith("home-")) queue("home", f.mid(5));
        else if (f.startsWith("open-")) m_openAfterInbox << f.mid(5);
        else if (f == "save-logs") queue("save-logs", "-");
    }
}

/* Megler's number for the first line of each app's log (a player knows none of its own): as the library starts, and once an update is in its place, after which this process may go on. */
void Library::tellVersion()
{
    QFile told(shared("library/version"));
    if (!told.open(QIODevice::ReadOnly) || told.readAll() != version().toUtf8()) {
        told.close();
        if (told.open(QIODevice::WriteOnly | QIODevice::Truncate)) told.write(version().toUtf8());
    }
    told.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther);
}

QString Library::version() const
{
    QFile f(appDir() + "/version.txt");
    if (f.open(QIODevice::ReadOnly)) return QString::fromUtf8(f.readAll()).trimmed();
    return "?";
}

/* ------------------------------------------------------------------------------------------------------------ texts */

void Library::loadStrings()
{
    bb::data::JsonDataAccess json;
    QString chosen = setting("megler.language"), lang;
    QStringList have;
    have << "de" << "en" << "es" << "fr" << "pt-BR" << "ru" << "vi" << "zh-CN";
    if (chosen.isEmpty() || chosen == "phone") {
        QString sys = QLocale::system().name().replace('_', '-');
        if (have.contains(sys)) lang = sys;
        else if (have.contains(sys.section('-', 0, 0))) lang = sys.section('-', 0, 0);
        else lang = "en";
    } else {
        lang = have.contains(chosen) ? chosen : "en";
    }
    m_language = lang;
    QString dir = appDir() + "/assets/strings/";
    m_english = json.load(dir + "en.json").toMap();
    QVariantMap bbEn = json.load(dir + "bb10.en.json").toMap();
    for (QVariantMap::const_iterator i = bbEn.constBegin(); i != bbEn.constEnd(); ++i) m_english[i.key()] = i.value();
    m_strings = lang == "en" ? m_english : json.load(dir + lang + ".json").toMap();
    if (lang != "en") {
        QVariantMap bb = json.load(dir + "bb10." + lang + ".json").toMap();
        for (QVariantMap::const_iterator i = bb.constBegin(); i != bb.constEnd(); ++i) m_strings[i.key()] = i.value();
    }
    log(QString("library: texts in %1 (%2 of them)").arg(lang).arg(m_strings.size()));
}

QString Library::t(const QString &key) const
{
    QVariant v = m_strings.value(key);
    if (!v.isValid()) v = m_english.value(key);
    if (!v.isValid()) return key;
    if (v.type() == QVariant::Map) {
        QVariantMap m = v.toMap();
        return m.value("other", m.value("many", m.value("one"))).toString();
    }
    return v.toString();
}

QString Library::tf(const QString &key, const QVariantMap &args) const
{
    QString s = t(key);
    for (QVariantMap::const_iterator i = args.constBegin(); i != args.constEnd(); ++i) s.replace("{" + i.key() + "}", i.value().toString());
    return s;
}

QString Library::tn(const QString &key, int n, const QVariantMap &args) const
{
    QVariant v = m_strings.value(key);
    if (!v.isValid()) v = m_english.value(key);
    QString s;
    if (v.type() == QVariant::Map) {
        QVariantMap m = v.toMap();
        QString form;
        if (m_language == "ru") {
            int a = n % 10, b = n % 100;
            form = a == 1 && b != 11 ? "one" : a >= 2 && a <= 4 && (b < 12 || b > 14) ? "few" : "many";
        } else {
            form = n == 1 ? "one" : "other";
        }
        s = m.value(form, m.value("other", m.value("many", m.value("one")))).toString();
    } else {
        s = v.isValid() ? v.toString() : key;
    }
    s.replace("{n}", QString::number(n));
    for (QVariantMap::const_iterator i = args.constBegin(); i != args.constEnd(); ++i) s.replace("{" + i.key() + "}", i.value().toString());
    return s;
}

/* -------------------------------------------------------------------------------------------------------- the list */

/* What Megler read of the package's APK (library/<package>.json). Read again where the file is another: this is asked for after every step, with the user's finger on the list. */
QVariantMap Library::described(const QString &pkg)
{
    const QFileInfo told(shared("library/" + pkg + ".json"));
    const QString stamp = QString("%1 %2").arg(told.lastModified().toMSecsSinceEpoch()).arg(told.size());
    if (m_described.value(pkg).first != stamp) m_described[pkg] = qMakePair(stamp, told.exists() ? bb::data::JsonDataAccess().load(told.filePath()).toMap() : QVariantMap());
    return m_described.value(pkg).second;
}

static const char *const ANDROID_SETTINGS = "com.android.settings";

/*
 * An app that Megler brings in its package, but for Google's, which the settings have a choice of: Android's own Settings. "": there is none of that name, or this Megler was made without.
 */
static QString broughtApk(const QString &package)
{
    const QString own = QDir::currentPath() + "/app/native/platform-apps/AndroidSettings.apk";
    return package == ANDROID_SETTINGS && QFile::exists(own) ? own : QString();
}

void Library::installBrought(const QString &package)
{
    const QString apk = broughtApk(package);
    if (apk.isEmpty() || takes(apk)) return;
    if (!m_broughtWanted.contains(package)) m_broughtWanted << package;
    addFile(apk);
}

void Library::reload()
{
    QDir apks(shared("apks"));
    QStringList files = apks.entryList(QStringList() << "*.apk", QDir::Files, QDir::Name);
    QVariantList list, shown;
    foreach (const QString &file, files) {
        QString pkg = file.left(file.length() - 4);
        QVariantMap a;
        const QVariantMap r = described(pkg);
        QFile home(shared("library/" + pkg + ".home"));
        a["package"] = pkg;
        a["label"] = r.value("label", pkg).toString().isEmpty() ? pkg : r.value("label", pkg).toString();
        a["version"] = r.value("versionName").toString();
        a["versionCode"] = r.value("versionCode");
        a["minSdk"] = r.value("minSdk");
        a["targetSdk"] = r.value("targetSdk");
        a["engine"] = r.value("engine").toString();
        a["abi"] = r.value("abi").toString();
        a["activity"] = r.value("activity").toString();
        a["nativeLibrary"] = r.value("nativeLibrary").toString();
        a["read"] = !r.isEmpty();
        a["ok"] = r.value("ok", false).toBool();
        a["runnable"] = r.value("runnable", false).toBool();
        a["reason"] = r.value("reason").toString();
        a["splits"] = QFileInfo(shared("apks/" + pkg + ".apk.splits")).isDir();
        QString icon = shared("library/" + pkg + ".png");
        a["icon"] = QFile::exists(icon) ? QString("file://") + icon : QString("asset:///images/android.png");
        a["home"] = home.exists();
        /* (A BAR of the app was made before: it was on the home screen once, so it can be Restored after Archive.) */
        a["archived"] = !home.exists() && QFile::exists(shared("library/" + pkg + ".form"));
        if (home.open(QIODevice::ReadOnly)) a["homeVersion"] = QString::fromUtf8(home.readAll()).trimmed();
        QString st;
        if (r.isEmpty()) st = t("library.reading");
        else if (!r.value("ok", false).toBool()) st = t("library.status.unreadable");
        else if (!r.value("runnable", false).toBool()) st = t("library.status.cannotRun");
        else if (home.exists()) st = t("library.installed");
        else st = t("library.notInstalled");
        a["state"] = st;
        list << a;
    }
    /*
     * Android's Settings stay in the list where they are not in the library, as an app that is not installed, and are installed from there: put in once by themselves, they were gone for
     * good once they had been taken away, and nobody could have them back. (What is said of them: megler-lib.sh, brought_told.)
     */
    shown = list;
    if (!files.contains(QString(ANDROID_SETTINGS) + ".apk") && !broughtApk(ANDROID_SETTINGS).isEmpty()) {
        const QVariantMap r = described(ANDROID_SETTINGS);
        const QString icon = shared(QString("library/") + ANDROID_SETTINGS + ".png");
        QVariantMap a;
        int at = 0;
        a["package"] = ANDROID_SETTINGS;
        a["label"] = r.value("label").toString().isEmpty() ? QString("Settings") : r.value("label").toString();
        a["version"] = r.value("versionName").toString();
        a["icon"] = QFile::exists(icon) ? QString("file://") + icon : QString("asset:///images/android.png");
        a["home"] = a["read"] = a["runnable"] = false;
        a["brought"] = true;
        a["state"] = t("library.notInstalled");
        while (at < shown.size() && shown.at(at).toMap().value("package").toString() < ANDROID_SETTINGS) at++;
        shown.insert(at, a);
    }
    if (shown != m_shown) m_appsRevision++;
    m_apps = list;
    m_shown = shown;
    emit appsChanged();
}

QVariantMap Library::app(const QString &package) const
{
    foreach (const QVariant &v, m_shown)
        if (v.toMap().value("package").toString() == package) return v.toMap();
    return QVariantMap();
}

QStringList Library::downloads() const
{
    QStringList out;
    QStringList where;
    where << "/accounts/1000/shared/downloads" << "/accounts/1000/shared/documents" << "/accounts/1000/removable/sdcard"
          << "/accounts/1000/removable/sdcard/downloads";
    foreach (const QString &d, where) {
        QDir dir(d);
        foreach (const QFileInfo &fi, dir.entryInfoList(QStringList() << "*.apk" << "*.apks" << "*.xapk" << "*.apkm", QDir::Files, QDir::Time))
            out << fi.absoluteFilePath();
    }
    return out;
}

/* ----------------------------------------------------------------------------------------------------------- steps */

void Library::refresh() { queue("inbox", "-"); }

void Library::addFile(const QString &path)
{
    QString p = path;
    if (p.startsWith("file://")) p = p.mid(7);
    if (p.startsWith(shared("from-apps/"))) {
        QFile said(p + ".taken");
        said.open(QIODevice::WriteOnly);
    }
    queue("import", p);
}

/* Whether that file is on its way into the library. */
bool Library::takes(const QString &path) const
{
    if (m_proc && m_current.what == "import" && m_current.arg == path) return true;
    foreach (const Step &q, m_queue)
        if (q.what == "import" && q.arg == path) return true;
    return false;
}

/*
 * What apps handed over (from-apps/, the player's installs.c) and could not open Megler for: BlackBerry 10 lets no app that is behind others do that, and Play Store's download is over while its user is
 * elsewhere, as a rule. Looked for as Megler starts and comes to the front, and every five seconds while it runs. What has no .name yet is still being copied; what has one since a moment ago is, as a rule,
 * what Megler is just being opened for. After half an hour the app was told that its install failed, and may have brought another version since: then only what the library does not have at all.
 */
void Library::handedOver()
{
    const QDateTime now = QDateTime::currentDateTime();
    sayRunning();
    foreach (const QFileInfo &f, QDir(shared("from-apps")).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time | QDir::Reversed)) {
        const QString path = f.filePath();
        const QFileInfo named(path + ".name");
        if (path.endsWith(".name") || path.endsWith(".taken") || !named.exists() || takes(path)) continue;
        const int age = named.lastModified().secsTo(now);
        if (age < 8) continue;
        if (age > 1800) {
            const QString package = fromAppsName(path).remove(QRegExp("\\.(apks|apk|xapk|apkm|zip)$"));
            if (package.count('.') < 1 || QFile::exists(shared("apks/" + package + ".apk"))) continue;
        }
        log(QString("library: %1 was handed over %2 s ago, and Megler was not opened for it: taken in").arg(path).arg(age));
        addFile(path);
    }
}

void Library::installHome(const QString &package) { queue("home", package); }
void Library::uninstall(const QString &package) { queue("uninstall", package); }
void Library::remove(const QString &package) { queue("remove", package); }
void Library::clearDataNow(const QString &package) { queue("clear-data-now", package); }
void Library::clearData(const QString &package) { queue("clear-data", package); }
void Library::clearCache(const QString &package) { queue("clear-cache", package); }
void Library::checkRoot() { queue("root-check", "-"); }
void Library::saveLogs() { queue("save-logs", "-"); }

/* The app's own app, started by its invoke target (megler.<package>.open); made and installed first if it is not there. */
void Library::open(const QString &package)
{
    QVariantMap a = app(package);
    if (!a.value("home").toBool()) {
        m_launchAfterHome << package;
        if (a.value("brought").toBool()) installBrought(package);
        else installHome(package);
        return;
    }
    bb::system::InvokeRequest req;
    req.setTarget("megler." + package + ".open");
    req.setAction("bb.action.OPEN");
    req.setMimeType("application/x-megler");
    bb::system::InvokeTargetReply *reply = m_invoke->invoke(req);
    log(QString("library: open %1 (%2)").arg(package).arg(reply ? "asked" : "not asked"));
    if (reply) {
        reply->setParent(this);
        reply->setProperty("megler.package", package);
        connect(reply, SIGNAL(finished()), this, SLOT(onInvoked()));
    } else {
        queue("launch", package);
    }
}

void Library::openUrl(const QString &url)
{
    bb::system::InvokeRequest req;
    req.setUri(url);
    req.setAction("bb.action.OPEN");
    bb::system::InvokeTargetReply *reply = m_invoke->invoke(req);
    if (reply) {
        reply->setParent(this);
        connect(reply, SIGNAL(finished()), reply, SLOT(deleteLater()));
    }
}

/*
 * An app that ended itself to be started again ("restart to apply"): opened once its process is gone, which has a lock on its code's folder for as long as it runs (app/bb10/player.c, code_folder). It cannot do that itself:
 * BlackBerry 10 ends with an app whatever it has started.
 */
void Library::onRestart()
{
    struct flock l;
    const int fd = ::open(shared("aot/" + m_restarts + "/lock").toUtf8().constData(), O_RDWR);
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    const bool runs = fd >= 0 && fcntl(fd, F_GETLK, &l) == 0 && l.l_type != F_UNLCK;
    if (fd >= 0) ::close(fd);
    if (runs && ++m_restartsTurns < 50) return;
    m_restartTimer->stop();
    if (!runs) open(m_restarts);
    else log("library: " + m_restarts + " has not ended in a quarter of a minute: not opened again");
}

void Library::onInvokedWith(const bb::system::InvokeRequest &request)
{
    /* (Android's Settings, Storage: "Free up space" -- megler:storage, the player's keyboard.c.) */
    if (request.mimeType() == "application/x-megler-storage") {
        const QString asked = QString::fromUtf8(request.data());
        if (asked.startsWith("restart ")) {
            m_restarts = asked.mid(8).trimmed();
            m_restartsTurns = 0;
            log("library: asked to open " + m_restarts + " again, which is ending");
            m_restartTimer->start(300);
            return;
        }
        /* (And "App permissions": megler:permissions, or an app's own.) */
        if (asked.startsWith("permissions")) {
            const QString of = asked.mid(11).trimmed();
            log("library: asked for the permissions of " + (of.isEmpty() ? QString("the apps") : of));
            emit askPermissions(app(of).isEmpty() ? QString() : of);
            return;
        }
        log("library: asked for Free Up Space");
        emit askFreeSpace();
        return;
    }
    if (request.mimeType() == "application/x-megler-uninstall") {
        QStringList parts = QString::fromUtf8(request.data()).split('\n');
        askUninstall(parts.value(0).trimmed(), parts.value(1).trimmed());
        return;
    }
    QString path = request.uri().toLocalFile();
    if (path.isEmpty()) path = request.uri().toString();
    log(QString("library: asked to open %1 (%2)").arg(path, request.mimeType()));
    /* (Asked twice for one, or by a notification that was pressed after Megler had found it by itself.) */
    if (path.startsWith(shared("from-apps/")) && (takes(path) || !QFile::exists(path))) {
        log("library: it has that already");
        return;
    }
    if (!path.isEmpty()) addFile(path);
}

/*
 * An app's uninstall of another (megler_system_host.uninstall_app: the player's cards.c, for Google Play's Uninstall or an
 * ACTION_DELETE): the user asked, as Android's package installer asks. Yes takes the app away as the app page's Remove
 * does -- from the home screen and from the library; no is installs/<package>.uninstall.txt, "declined", which the
 * asking app's installer reads (megler.Installs).
 */
void Library::askUninstall(const QString &package, const QString &by)
{
    QVariantMap a = app(package), b = app(by), args, byArgs;
    log(QString("library: %1 asks to uninstall %2").arg(by.isEmpty() ? "an app" : by, package));
    if (package.isEmpty() || package.contains('/')) return;
    if (a.isEmpty()) {
        installOutcome(package + ".uninstall", "failed", "Not in Megler's library");
        return;
    }
    args["app"] = a.value("label").toString().isEmpty() ? package : a.value("label").toString();
    byArgs["app"] = b.value("label").toString().isEmpty() ? (by.isEmpty() ? package : by) : b.value("label").toString();
    bb::system::SystemDialog *d = new bb::system::SystemDialog(t("uninstall.button"), t("common.cancel"), this);
    d->setTitle(tf("uninstall.confirm.title", args));
    d->setBody(tf("uninstall.confirm.asked", byArgs));
    d->setProperty("megler.package", package);
    /* The return key is Cancel, not the confirm button (the default's default): on the Leap, 2026-12-18, an uninstall was
       answered yes five seconds after the question came up, with no one touching the phone. */
    d->setDefaultButton(d->cancelButton());
    d->setProperty("megler.shown", QDateTime::currentMSecsSinceEpoch());
    connect(d, SIGNAL(finished(bb::system::SystemUiResult::Type)), this, SLOT(onUninstallAnswered(bb::system::SystemUiResult::Type)));
    d->show();
}

void Library::onUninstallAnswered(bb::system::SystemUiResult::Type result)
{
    bb::system::SystemDialog *d = qobject_cast<bb::system::SystemDialog *>(sender());
    if (!d) return;
    QString package = d->property("megler.package").toString();
    qint64 shown = d->property("megler.shown").toLongLong(), after = QDateTime::currentMSecsSinceEpoch() - shown;
    log(QString("library: uninstall %1: the question answered %2 after %3 ms").arg(package).arg((int)result).arg(after));
    /* (a yes within the first second is no one's: the question had not been read) */
    if (result == bb::system::SystemUiResult::ConfirmButtonSelection && after >= 1000) {
        log("library: uninstall " + package + ": the user said yes");
        remove(package);
    } else {
        log("library: uninstall " + package + ": the user said no");
        installOutcome(package + ".uninstall", "declined", "The user said no");
    }
    d->deleteLater();
}

/* The navigator's answer to an open: where the app's invoke target is not known (a BAR made before Megler gave one),
   the launcher starts it, as root. */
void Library::onInvoked()
{
    bb::system::InvokeTargetReply *reply = qobject_cast<bb::system::InvokeTargetReply *>(sender());
    if (!reply) return;
    QString package = reply->property("megler.package").toString();
    if (reply->error() != bb::system::InvokeReplyError::None) {
        log(QString("library: open %1: the navigator said %2; the launcher then").arg(package).arg((int)reply->error()));
        queue("launch", package);
    }
    reply->deleteLater();
}

void Library::queue(const QString &what, const QString &arg)
{
    Step s;
    s.what = what;
    s.arg = arg;
    foreach (const Step &q, m_queue)
        if (q.what == what && q.arg == arg) return;
    m_queue << s;
    if (!m_proc) next();
}

/* The dots an inch apps are told of, by which a bundle's splits are chosen: Megler's setting, else by the screen, as the player has it (app/bb10/player.c, density_of). */
static int densityOf(const QString &set)
{
    const QSize screen = bb::device::DisplayInfo().pixelSize();
    const int across = qMin(screen.width(), screen.height());
    if (set.toInt() > 0) return set.toInt();
    return across >= 1000 ? 480 : across >= 650 || across <= 0 ? 320 : 240;
}

void Library::next()
{
    if (m_proc || m_queue.isEmpty()) {
        if (!m_proc && !m_status.isEmpty()) {
            m_status.clear();
            emit statusChanged();
        }
        if (!m_proc) keepAwake(false);
        /* (Update All of a new Megler done: not again for this version.) */
        if (!m_proc && m_afterUpdate) {
            m_afterUpdate = false;
            setSetting("megler.afterUpdate.done", version());
            log("library: after the update: done");
            emit appsChanged();
        }
        if (!m_proc && m_compileReady) compileMissing();
        if (!m_proc) pushLook();
        return;
    }
    m_current = m_queue.takeFirst();
    m_out.clear();
    m_error.clear();
    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    QStringList env = QProcess::systemEnvironment();
    env << "MEGLER_PLAYER=" + appDir() + "/megler-player";
    env << "MEGLER_LANGS=" + phoneLocale().section('-', 0, 0) + ",en";
    env << "MEGLER_DPI=" + QString::number(densityOf(setting("megler.density")));
    m_proc->setEnvironment(env);
    connect(m_proc, SIGNAL(readyRead()), this, SLOT(onOutput()));
    connect(m_proc, SIGNAL(finished(int, QProcess::ExitStatus)), this, SLOT(onFinished(int, QProcess::ExitStatus)));
    log(QString("library: %1 %2").arg(m_current.what, m_current.arg));
    nothingOfOurs();
    m_proc->start("/bin/sh", QStringList() << appDir() + "/megler-lib.sh" << m_current.what << m_current.arg);
    m_status = stepText("step: " + m_current.what + " " + m_current.arg);
    emit statusChanged();
    keepAwake(true);
}

/*
 * What this process has open is none of a child's: its windows', the home screen's, the keyboard service's. The last kept Megler from ending on 2026-12-28, as
 * the system closed it for a new one while a child was installing an app: its one thread left stood in a message to that service, and only the phone's restart
 * helped.
 */
void Library::nothingOfOurs()
{
    for (int fd = 3; fd < 1024; fd++) {
        const int flags = fcntl(fd, F_GETFD);
        if (flags >= 0 && !(flags & FD_CLOEXEC)) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    }
}

/* The screen kept on while the library works (BB10 locks it, and stops an app that is not in front, in a minute). */
void Library::keepAwake(bool on)
{
    bb::cascades::Window *w = bb::cascades::Application::instance() ? bb::cascades::Application::instance()->mainWindow() : 0;
    if (w) w->setScreenIdleMode(on ? bb::cascades::ScreenIdleMode::KeepAwake : bb::cascades::ScreenIdleMode::Normal);
}

/* "step: unpack x.apks" said as the W10M shell says it, in the library's language. */
QString Library::stepText(const QString &line) const
{
    QString rest = line.mid(6).trimmed();
    QString verb = rest.section(' ', 0, 0), name = rest.section(' ', 1);
    QVariantMap args;
    args["name"] = name;
    args["app"] = name;
    if (verb == "copy") return tf("library.import.copying", args);
    if (verb == "unpack") return tf("library.import.unpacking", args);
    if (verb == "read") return tf("library.import.opening", args);
    if (verb == "make") return t("separate.making") + " " + name;
    if (verb == "install") return tf("bb10.installing", args);
    if (verb == "uninstall") return t("separate.uninstalling");
    if (verb == "android" || verb == "android-root") return t("bb10.androidRoot");
    if (verb == "zip") return t("app.data.installing") + ": " + name.section('/', -1, -1);
    if (verb == "clear-data-now") return t("app.uninstallApp.removeData") + QChar(0x2026);
    if (verb == "probe") return t("checks.running.probe").section(QChar(0x2026), 0, 0) + QChar(0x2026);
    if (verb == "inbox") return t("library.reading");
    if (verb == "bundled" || verb == "home-same") return t("library.reading");
    if (verb == "self-install" || verb == "put-in-place" || verb == "Megler") return tf("ota.summary.installing", args);
    return rest;
}

void Library::onOutput()
{
    while (m_proc && m_proc->canReadLine()) {
        QString line = QString::fromUtf8(m_proc->readLine()).trimmed();
        if (line.isEmpty()) continue;
        log("  " + line);
        m_out += line + "\n";
        if (line.startsWith("step: ")) {
            m_status = stepText(line);
            emit statusChanged();
        } else if (line.startsWith("error: ")) {
            m_error = line.mid(7);
        } else if (line.startsWith("done: import ")) {
            m_lastDone = line.mid(13).trimmed();
            reload();
        }
    }
}

void Library::onFinished(int code, QProcess::ExitStatus status)
{
    onOutput();
    QString rest = QString::fromUtf8(m_proc->readAll());
    if (!rest.isEmpty()) {
        log(rest.trimmed());
        m_out += rest;
    }
    bool ok = status == QProcess::NormalExit && code == 0 && m_error.isEmpty();
    Step s = m_current;
    /* (An app its user took off the home screen by the phone's own way: made and put there again, and then opened. It said "launch failed" and did nothing: the logs of
       2026-12-28, Facebook Lite's.) */
    const bool again = s.what == "launch" && m_error.startsWith("not-home ") && !m_homeAgain.contains(s.arg);
    m_proc->deleteLater();
    m_proc = 0;
    log(QString("library: %1 %2 %3").arg(s.what, s.arg, ok ? "done" : "failed: " + m_error));
    /* (What is shown is what it means, not the tool's lines: "Megler not installed: player: root: /base/bin/__root did not run the script", as a phone whose root had gone said it.) */
    if (!ok && m_out.contains("no way to root")) m_error = t("bb10.root.no");
    reload();
    if (again) {
        m_homeAgain << s.arg;
        log("library: open " + s.arg + ": the phone has it no more: put on the home screen again");
        open(s.arg);
        next();
        return;
    }
    if (s.what == "put-in-place" && ok) putInPlace();
    if (s.what == "home-same") afterUpdateSame(m_out);
    if (s.what == "push" && s.arg == "on" && ok) pushBegin();
    if (s.what == "put-in-place" && !ok) {
        /* (What a start does first is still to be done where it began with this.) */
        m_otaNotInPlace = true;
        queue("android-root", "-");
        queue("bundled", "-");
        queue("inbox", "-");
    }
    QString pkg = s.what == "import" ? m_lastDone : s.arg;
    if (s.what == "root-check") emit rootChecked(ok, m_out);
    /* An app's install (from-apps/): taken in, then onto the home screen; what failed told to the app. */
    if (s.what == "import" && s.arg.startsWith(shared("from-apps/"))) {
        QString name = fromAppsName(s.arg);
        removeFromApps(s.arg);
        if (ok && !pkg.isEmpty()) {
            m_appInstalls[pkg] = name;
            queue("home", pkg);
        } else {
            installOutcome(name, "failed", m_error.isEmpty() ? QString("Megler could not take the APK in.") : m_error);
        }
    }
    if (s.what == "home" && m_appInstalls.contains(s.arg)) {
        QString name = m_appInstalls.take(s.arg);
        if (ok) installedFor(s.arg);
        if (!ok) installOutcome(name, "failed", m_error.isEmpty() ? QString("Megler could not install the app.") : m_error);
    }
    /* (Google Play services and Play Store, taken in, go on to the home screen.) */
    if (s.what == "import" && ok && (pkg == "com.google.android.gms" || pkg == "com.android.vending") && setting("megler.googlePlay") == "yes")
        googlePlayTick();
    /* (And so does what was asked for of Megler's own.) */
    if (s.what == "import" && s.arg == broughtApk(ANDROID_SETTINGS) && m_broughtWanted.removeAll(ANDROID_SETTINGS) && ok) queue("home", ANDROID_SETTINGS);
    if (s.what == "inbox") {
        googlePlayTick();
        if (m_otaAtStart) {
            m_otaAtStart = false;
            QString last = setting("megler.ota.last");
            if (last.isEmpty() || QDateTime::fromString(last, Qt::ISODate).secsTo(QDateTime::currentDateTime()) > 3600) {
                setSetting("megler.ota.last", QDateTime::currentDateTime().toString(Qt::ISODate));
                checkOta();
            }
        }
        if (m_updateAll) {
            m_updateAll = false;
            updateAll();
        } else {
            afterUpdateStart();
        }
        if (m_homeAll) {
            m_homeAll = false;
            foreach (const QVariant &v, m_apps) {
                QVariantMap a = v.toMap();
                if (a.value("runnable").toBool() && !a.value("home").toBool()) queue("home", a.value("package").toString());
            }
        }
        foreach (const QString &p, m_openAfterInbox) open(p);
        m_openAfterInbox.clear();
        /* (The library is read: what has no compiled code gets it once there is nothing else to do.) */
        m_compileReady = true;
        /* (An app asks for its compile as it runs, and may be closed long after: looked at again while the library is open, in front or not.) */
        m_compileTimer->start(300000);
    }
    if (s.what == "clear-cache" && ok) {
        if (app(pkg).value("home").toBool()) settle(pkg);
        else cacheEnded(pkg, false);
    } else {
        emit finished(s.what, pkg, ok, ok ? m_out : m_error);
        if (s.what == "clear-cache" && m_freeing) cacheEnded(pkg, false);
    }
    if (s.what == "home" && m_launchAfterHome.contains(s.arg)) {
        m_launchAfterHome.removeAll(s.arg);
        if (ok) open(s.arg);
    }
    next();
}

/* -------------------------------------------------------------------------------------------------------- settings */

QString Library::setting(const QString &key) const
{
    QFile f(shared("settings.ini"));
    if (!f.open(QIODevice::ReadOnly)) return QString();
    QTextStream in(&f);
    in.setCodec("UTF-8");
    while (!in.atEnd()) {
        QString line = in.readLine();
        if (line.startsWith(key + "=")) return line.mid(key.length() + 1).trimmed();
    }
    return QString();
}

/* The settings' file to be written anew. (One that root made -- a kit's script, somebody's own hand over SSH -- is not Megler's to write, but it is to take away: nothing that was set was kept, on the Leap.) */
static bool writable(QFile &f)
{
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) || (f.remove() && f.open(QIODevice::WriteOnly | QIODevice::Truncate));
}

void Library::setSetting(const QString &key, const QString &value)
{
    QFile f(shared("settings.ini"));
    QStringList lines;
    if (setting(key) == value) return;
    if (f.open(QIODevice::ReadOnly)) {
        QTextStream in(&f);
        in.setCodec("UTF-8");
        while (!in.atEnd()) {
            QString line = in.readLine();
            if (!line.startsWith(key + "=") && !line.trimmed().isEmpty()) lines << line;
        }
        f.close();
    }
    if (!value.isEmpty()) lines << key + "=" + value;
    if (writable(f)) {
        QTextStream out(&f);
        out.setCodec("UTF-8");
        foreach (const QString &l, lines) out << l << "\n";
    }
    log(QString("library: setting %1 = %2").arg(key, value.isEmpty() ? "(as in Megler)" : value));
    if (key == "megler.language") loadStrings();
}

/* Every setting of one app's own. */
void Library::forgetSettings(const QString &package)
{
    QFile f(shared("settings.ini"));
    QStringList lines;
    bool any = false;
    if (package.isEmpty() || !f.open(QIODevice::ReadOnly)) return;
    foreach (const QString &line, QString::fromUtf8(f.readAll()).split('\n')) {
        bool own = line.startsWith("app." + package + ".");
        /* (com.foo's are not com.foo.bar's.) */
        foreach (const QVariant &v, m_apps) {
            QString other = v.toMap().value("package").toString();
            if (own && other.startsWith(package + ".") && line.startsWith("app." + other + ".")) own = false;
        }
        if (own) any = true;
        else if (!line.trimmed().isEmpty()) lines << line;
    }
    f.close();
    if (!any || !writable(f)) return;
    foreach (const QString &l, lines) f.write((l + "\n").toUtf8());
}

QString Library::phoneLocale() const { return QLocale::system().name().replace('_', '-'); }

/* ------------------------------------------------------------------------------------------------------------- log */

void Library::log(const QString &line) const
{
    QFile f(shared("logs/library.log"));
    if (f.size() > 512 * 1024) {
        QFile::remove(shared("logs/library.prev.log"));
        QFile::rename(shared("logs/library.log"), shared("logs/library.prev.log"));
    }
    if (f.open(QIODevice::Append)) {
        f.write(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss ").toUtf8());
        f.write(line.toUtf8());
        f.write("\n");
    }
}

static QString tailOf(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QString();
    qint64 size = f.size();
    if (size > 48 * 1024) f.seek(size - 48 * 1024);
    return QString::fromUtf8(f.readAll());
}

QString Library::logText() const { return tailOf(shared("logs/library.log")); }
QString Library::appLogText(const QString &package) const { return tailOf(shared("logs/" + package + ".log")); }
