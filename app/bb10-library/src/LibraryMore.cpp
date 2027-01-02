/*
 * The library's parts that are the W10M shell's beside its list: Google Play at the first start (ui/GooglePlay there), an
 * app's permissions (ui/PermissionsScreen, player/PermissionRules), the phone's folders in /sdcard (ui/SharedFolders),
 * Megler's updates from GitHub (ui/Ota) and Update All (shell/AfterUpdate).
 */
#include "Library.hpp"

#include <bb/data/JsonDataAccess>
#include <bb/device/BatteryInfo>
#include <bb/device/HardwareInfo>
#include <bb/system/SystemDialog>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTimer>
#include <QStringList>
#include <QUrl>

#include <sys/statvfs.h>
#include <unistd.h>

static QString sharedPath(const QString &rel) { return QString("/accounts/1000/shared/misc/megler/") + rel; }

/* ------------------------------------------------------------------------------------------------------- Google Play */

/* Google's APKs, which Megler brings in its package (google/, tools/build-library-qnx.sh); one made without them has them of the shared folder's bundled/, where a cable may put them. */
static const char *const GMS_APK = "PrebuiltGmsCore.apk", *const STORE_APK = "Phonesky.apk";
static QString brought(const QString &name)
{
    const QString own = QDir::currentPath() + "/app/native/google/" + name, given = sharedPath("bundled/" + name);
    return QFile::exists(own) ? own : QFile::exists(given) ? given : QString();
}

bool Library::googlePlayBundled() const { return !brought(GMS_APK).isEmpty() || !brought(STORE_APK).isEmpty(); }

bool Library::googleServicesInstalled() const { return QFile::exists(sharedPath("apks/com.google.android.gms.apk")); }

/* mgcagent serves GmsCore; the library carries its metadata-only GMS manifest APK (services/mgcagent-gms.apk). */
bool Library::mgcagentAvailable() const { return QFile::exists(sharedPath("services/mgcagent-gms.apk")); }

bool Library::phoneHasKeys() const { return bb::device::HardwareInfo().isPhysicalKeyboardDevice(); }

/*
 * At every start, once the library has read its inbox: the question while it was never answered and Megler has Google's
 * APKs (brought); once Google Play is wanted, Google Play services and then Google Play Store taken into the library and
 * put on the home screen where they are not -- nothing waits for them: apps run with microG meanwhile (the owner's word on
 * W10M, 2026-11-04: never block apps on it). One who has put both in already is not asked: that is the answer.
 */
void Library::googlePlayTick()
{
    QString choice = setting("megler.googlePlay");
    if (!googlePlayBundled()) return;
    if (choice.isEmpty()) {
        if (googleServicesInstalled() && QFile::exists(sharedPath("apks/com.android.vending.apk"))) setSetting("megler.googlePlay", "yes");
        else emit askGooglePlay();
        return;
    }
    if (choice != "yes") return;
    if (!googleServicesInstalled() && !brought(GMS_APK).isEmpty()) addFile(brought(GMS_APK));
    if (!QFile::exists(sharedPath("apks/com.android.vending.apk")) && !brought(STORE_APK).isEmpty()) addFile(brought(STORE_APK));
    if (googleServicesInstalled() && !QFile::exists(sharedPath("library/com.google.android.gms.home"))) installHome("com.google.android.gms");
    if (QFile::exists(sharedPath("apks/com.android.vending.apk")) && !QFile::exists(sharedPath("library/com.android.vending.home")))
        installHome("com.android.vending");
}

void Library::answerGooglePlay(bool wanted)
{
    setSetting("megler.googlePlay", wanted ? "yes" : "no");
    setSetting("megler.googleServices", wanted ? "" : "microg");
    googlePlayTick();
}

/* Settings' choice of the services apps run with. Google's own, by one who had answered microG and has not got them: installed now, with Play Store. */
void Library::chooseGoogleServices(const QString &chosen, const QString &before)
{
    if (chosen != "microg" && before == "microg" && !googleServicesInstalled() && googlePlayBundled()) answerGooglePlay(true);
    else setSetting("megler.googleServices", chosen == "microg" ? "microg" : "");
}

/* ------------------------------------------------------------------------------------------------------- permissions */

struct PermissionGroup {
    const char *group;
    const char *permissions;           /* the Android permissions of it, without "android.permission.", space between */
};

static const PermissionGroup k_groups[] = {
    { "location", "ACCESS_FINE_LOCATION ACCESS_COARSE_LOCATION ACCESS_BACKGROUND_LOCATION" },
    { "camera", "CAMERA" },
    { "microphone", "RECORD_AUDIO" },
    { "storage", "READ_EXTERNAL_STORAGE WRITE_EXTERNAL_STORAGE" },
    { "read_media_visual", "READ_MEDIA_IMAGES READ_MEDIA_VIDEO READ_MEDIA_VISUAL_USER_SELECTED ACCESS_MEDIA_LOCATION" },
    { "read_media_aural", "READ_MEDIA_AUDIO" },
    { "sms", "SEND_SMS RECEIVE_SMS READ_SMS RECEIVE_WAP_PUSH RECEIVE_MMS READ_CELL_BROADCASTS" },
    { "phone", "READ_PHONE_STATE READ_PHONE_NUMBERS CALL_PHONE ANSWER_PHONE_CALLS ADD_VOICEMAIL USE_SIP ACCEPT_HANDOVER" },
    { "call_log", "READ_CALL_LOG WRITE_CALL_LOG PROCESS_OUTGOING_CALLS" },
    { "contacts", "READ_CONTACTS WRITE_CONTACTS GET_ACCOUNTS" },
    { "calendar", "READ_CALENDAR WRITE_CALENDAR" },
    { "sensors", "BODY_SENSORS BODY_SENSORS_BACKGROUND" },
    { "nearby_devices", "BLUETOOTH_SCAN BLUETOOTH_CONNECT BLUETOOTH_ADVERTISE NEARBY_WIFI_DEVICES UWB_RANGING" },
    { "notifications", "POST_NOTIFICATIONS" },
    { "activity_recognition", "ACTIVITY_RECOGNITION" },
};

QVariantList Library::permissionsOf(const QString &package) const
{
    bb::data::JsonDataAccess json;
    QVariantMap r = json.load(sharedPath("library/" + package + ".json")).toMap();
    QStringList asked;
    foreach (const QVariant &v, r.value("permissions").toList()) asked << v.toString().section('.', -1);
    QVariantList out;
    for (size_t i = 0; i < sizeof(k_groups) / sizeof(k_groups[0]); i++) {
        QStringList perms = QString(k_groups[i].permissions).split(' ');
        bool wants = false;
        foreach (const QString &p, perms) if (asked.contains(p)) wants = true;
        if (!wants) continue;
        QVariantMap g;
        QString group = k_groups[i].group;
        g["group"] = group;
        g["title"] = t("permission." + group + ".title");
        g["state"] = setting("app." + package + ".permission." + group);
        out << g;
    }
    return out;
}

/* state: "granted", "denied-fixed" (Don't allow), "ask" (every time), "" (as by default: decided at the first request). */
void Library::setPermission(const QString &package, const QString &group, const QString &state)
{
    setSetting("app." + package + ".permission." + group, state);
}

/* ----------------------------------------------------------------------------------------------------------- folders */

static const char *const k_folders[][2] = {
    { "Download", "/accounts/1000/shared/downloads" }, { "Documents", "/accounts/1000/shared/documents" },
    { "Music", "/accounts/1000/shared/music" },        { "Pictures", "/accounts/1000/shared/photos" },
    { "Movies", "/accounts/1000/shared/videos" },      { "DCIM", "/accounts/1000/shared/camera" },
    { "Books", "/accounts/1000/shared/books" },        { "Podcasts", "/accounts/1000/shared/voice" },
    { "SD Card", "/accounts/1000/removable/sdcard" },
};

QVariantList Library::folders(const QString &package) const
{
    QString key = package.isEmpty() ? "megler.folders" : "app." + package + ".folders";
    QString list = setting(key);
    if (list.isEmpty() && !package.isEmpty()) list = setting("megler.folders");
    QStringList on = list.split(',', QString::SkipEmptyParts);
    QVariantList out;
    for (size_t i = 0; i < sizeof(k_folders) / sizeof(k_folders[0]); i++) {
        if (!QFileInfo(k_folders[i][1]).isDir()) continue;
        QVariantMap f;
        f["name"] = k_folders[i][0];
        f["path"] = k_folders[i][1];
        f["on"] = list.isEmpty() || on.contains(k_folders[i][0]);
        out << f;
    }
    return out;
}

/*
 * One of them given or taken. What the phone has not just now, an SD card, stays as it was; and with all of them given there is no list: one that names those of today
 * would keep a card put in tomorrow from the apps. (An app's own list goes over Megler's, so it is written out where Megler's leaves some out.)
 */
void Library::setFolder(const QString &package, const QString &name, bool on)
{
    const QString key = package.isEmpty() ? "megler.folders" : "app." + package + ".folders", all = setting("megler.folders");
    QString had = setting(key);
    QStringList list;
    bool every = true;
    if (had.isEmpty() && !package.isEmpty()) had = all;
    for (size_t i = 0; i < sizeof(k_folders) / sizeof(k_folders[0]); i++) {
        const QString n = k_folders[i][0];
        if (n == name ? on : had.isEmpty() || had.split(',').contains(n)) list << n;
        else every = false;
    }
    setSetting(key, every && (package.isEmpty() || all.isEmpty()) ? QString() : list.isEmpty() ? QString("none") : list.join(","));
}

/* ------------------------------------------------------------------------------------------------- Megler's updates */

/* Versions as "0.1.0.12": number by number. */
static int compareVersions(const QString &a, const QString &b)
{
    QStringList x = a.split('.'), y = b.split('.');
    for (int i = 0; i < qMax(x.size(), y.size()); i++) {
        int p = i < x.size() ? x[i].toInt() : 0, q = i < y.size() ? y[i].toInt() : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

/*
 * GitHub's releases of Megler for BlackBerry 10 (vietsman/megler-bb10, the fork that builds the BlackBerry 10 packages), the newest first: the first with a BAR for BlackBerry 10
 * (an asset named Megler-BB10-<version>.bar) newer than this Megler is offered. Asked with the player's fetch tool
 * (app/bb10/fetch.c), since BB10's Qt 4 could not shake hands with GitHub; it goes on where a connection was cut, and
 * compares what came with the SHA-256 GitHub gives of the asset.
 */
static QString installedPackage() { return QDir::currentPath() + "/app/native"; }
static QString player() { return installedPackage() + "/megler-player"; }

/*
 * Where an update leaves the files that are to be put in this Megler's place, by root: a folder of its own, which no other app writes to. Another each time, and looked for by the list of the one it is in: a file that was put
 * in its place may be found for a while by the name it had here, and a new one written by that name would go into the program that runs (megler-lib.sh, android-root).
 */
static QStringList putInPlaceFolders()
{
    QStringList all;
    const QString in = QDir::currentPath() + "/data";
    foreach (const QString &f, QDir(in).entryList(QStringList() << "ota-*", QDir::AllEntries | QDir::NoDotAndDotDot)) all << in + "/" + f;
    return all;
}

static void putInPlaceFoldersGone()
{
    foreach (const QString &f, putInPlaceFolders()) QProcess::execute("rm", QStringList() << "-rf" << f);
}

void Library::checkOta()
{
    if (m_otaProc) return;
    QDir().mkpath(sharedPath("ota"));
    m_otaProc = new QProcess(this);
    m_otaProc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_otaProc, SIGNAL(finished(int, QProcess::ExitStatus)), this, SLOT(onReleases(int, QProcess::ExitStatus)));
    nothingOfOurs();
    m_otaProc->start(player(), QStringList() << "--tool" << "fetch" << "https://api.github.com/repos/vietsman/megler-bb10/releases?per_page=15"
                                             << sharedPath("ota/releases.json"));
    m_otaState = t("ota.summary.asking");
    emit otaChanged();
}

void Library::onReleases(int code, QProcess::ExitStatus status)
{
    QString said = QString::fromUtf8(m_otaProc->readAll()).trimmed();
    m_otaProc->deleteLater();
    m_otaProc = 0;
    QString when = QDateTime::currentDateTimeUtc().toString("hh:mm");
    if (status != QProcess::NormalExit || code != 0) {
        QVariantMap a;
        a["why"] = said.isEmpty() ? QString("fetch %1").arg(code) : said;
        a["time"] = when;
        m_otaState = tf("ota.summary.failed", a);
        log("library: updates: GitHub not asked: " + said);
        emit otaChanged();
        return;
    }
    bb::data::JsonDataAccess json;
    QVariant answer = json.load(sharedPath("ota/releases.json"));
    if (json.hasError() || answer.type() != QVariant::List) {
        /* (Not "GitHub has no Megler": it was said of every answer that could not be read, half of one too.) */
        QVariantMap a;
        a["why"] = json.hasError() ? json.error().errorMessage().simplified() : QString("no list of releases");
        a["time"] = when;
        m_otaState = tf("ota.summary.failed", a);
        log("library: updates: GitHub's answer cannot be read: " + a["why"].toString() + " (" + said + ")");
        emit otaChanged();
        return;
    }
    QVariantList releases = answer.toList();
    QString best, url, digest, notes;
    qint64 size = 0;
    foreach (const QVariant &rv, releases) {
        QVariantMap r = rv.toMap();
        if (r.value("draft").toBool()) continue;
        foreach (const QVariant &av, r.value("assets").toList()) {
            QVariantMap a = av.toMap();
            QString name = a.value("name").toString();
            /*
             * Since 0.1.0.50. It was Megler_<version>_BB10.bar before, and 0.1.0.49 looks for that alone: no newer BAR is to have that name again, for its update of itself stands
             * still for good. The child that installs holds its connection to the keyboard service, it cannot end, and until the phone is restarted nothing takes its place
             * (seen on the Leap twice of two; nothingOfOurs has the cure).
             */
            QString v;
            if (name.startsWith("Megler-BB10-") && name.endsWith(".bar")) v = name.mid(12, name.length() - 12 - 4);
            else if (name.startsWith("Megler_") && name.endsWith("_BB10.bar")) v = name.mid(7, name.length() - 7 - 9);
            else continue;
            if (best.isEmpty() || compareVersions(v, best) > 0) {
                best = v;
                url = a.value("browser_download_url").toString();
                digest = a.value("digest").toString();
                size = a.value("size").toLongLong();
                notes = r.value("body").toString();
            }
        }
    }
    QVariantMap args;
    args["suffix"] = "BB10";
    args["time"] = when;
    if (best.isEmpty()) {
        m_otaState = tf("ota.summary.none", args) + " (" + QString::number(releases.size()) + ")";
    } else if (compareVersions(best, version()) <= 0) {
        args["version"] = version();
        m_otaState = tf("ota.summary.newest", args);
    } else {
        m_otaVersion = best;
        m_otaUrl = url;
        m_otaDigest = digest.startsWith("sha256:") ? digest.mid(7) : QString();
        m_otaSize = size;
        args["version"] = best;
        args["size"] = QString::number(size / 1048576.0, 'f', 1) + " MB";
        m_otaState = tf("ota.summary.found", args);
        /* (This Megler's package says of what blocks its files are: what changed is downloaded, most likely a small part of that.) */
        emit otaOffer(best, args["size"].toString() + (m_otaDigest.isEmpty() || !QFile::exists(installedPackage() + "/blocks.map") ? QString() : " " + t("bb10.ota.inPart")), notes.left(40000));
    }
    log("library: updates: " + m_otaState);
    emit otaChanged();
}

static QString megabytes(double bytes) { return QString::number(bytes / 1048576.0, 'f', 1) + " MB"; }

/* The download did not come about: said in Settings, and on the screen that is shown. */
void Library::otaFailed(const QString &why)
{
    QVariantMap a;
    a["version"] = m_otaVersion;
    a["why"] = why;
    m_otaState = tf("ota.notDownloaded", a);
    log("library: updates: " + m_otaState);
    emit otaChanged();
    emit finished("ota", QString(), false, m_otaState);
}

void Library::downloadOta()
{
    if (m_otaUrl.isEmpty() || m_otaProc) return;
    QDir().mkpath(sharedPath("ota"));
    m_otaFile = sharedPath("ota/Megler_" + m_otaVersion + "_BB10.bar");
    QFile::remove(m_otaFile + ".part");
    QFile::remove(m_otaFile + ".part.new");
    putInPlaceFoldersGone();
    m_putFrom = QDir::currentPath() + "/data/ota-" + QString::number(QDateTime::currentMSecsSinceEpoch());
    if (!QFile::exists(installedPackage() + "/blocks.map")) {
        /* (The file, and the new Megler beside this one for as long as it is installed, twice as large as its package. Where what changed alone is made, the player looks: "room: ".) */
        const qint64 needed = m_otaSize * 3 + (qint64(100) << 20);
        struct statvfs v;
        if (statvfs(sharedPath("ota").toUtf8().constData(), &v) == 0 && qint64(v.f_bavail) * v.f_frsize < needed) {
            QVariantMap a;
            a["free"] = megabytes(double(v.f_bavail) * v.f_frsize);
            a["needed"] = megabytes(needed);
            otaFailed(tf("bb10.ota.noRoom", a));
            return;
        }
    }
    m_otaStopped = false;
    m_otaProc = new QProcess(this);
    m_otaProc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_otaProc, SIGNAL(readyReadStandardOutput()), this, SLOT(onOtaSays()));
    connect(m_otaProc, SIGNAL(finished(int, QProcess::ExitStatus)), this, SLOT(onOtaDownloaded(int, QProcess::ExitStatus)));
    m_otaRead.clear();
    m_otaSaid.clear();
    m_otaRoom.clear();
    m_otaCame = m_otaToCome = 0;
    m_otaPut = -1;
    nothingOfOurs();
    /* (What of it this Megler's own package has is taken from there, and the rest downloaded, as Megler for Windows 10 Mobile updates itself: the files that changed alone, to be put in this one's
       place, or where that cannot be the package.) */
    m_otaProc->start(player(), QStringList() << "--tool" << "update" << m_otaUrl << m_otaFile + ".part" << (m_otaDigest.isEmpty() ? QString("-") : "sha256:" + m_otaDigest)
                                             << QString::number(m_otaSize) << installedPackage() << (m_otaNotInPlace ? QString("-") : m_putFrom));
    if (!m_otaTimer) {
        m_otaTimer = new QTimer(this);
        connect(m_otaTimer, SIGNAL(timeout()), this, SLOT(onOtaProgress()));
    }
    m_otaTimer->start(1000);
    onOtaProgress();
}

void Library::stopOta()
{
    if (!otaRuns()) return;
    m_otaStopped = true;
    m_otaProc->kill();
}

/* What the player says meanwhile, by lines (app/bb10/update.h): how far it is, where what changed is downloaded; and the rest, for the end. */
void Library::onOtaSays()
{
    int end;
    m_otaRead += m_otaProc->readAll();
    while ((end = m_otaRead.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(m_otaRead.left(end)).trimmed();
        const QStringList words = line.split(' ');
        m_otaRead.remove(0, end + 1);
        if (words[0] == "part:" && words.size() == 4) {
            m_otaCame = words[1].toLongLong();
            m_otaToCome = words[2].toLongLong();
        } else if (words[0] == "put:" && words.size() == 2) {
            m_otaPut = words[1].toInt();
        } else if (words[0] == "room:" && words.size() == 3) {
            m_otaRoom = words;
        } else if (!line.isEmpty()) {
            if (words[0] == "whole:" || words[0] == "package:") {
                m_otaToCome = 0;
                m_otaPut = -1;
                log("library: updates: " + QString(words[0] == "whole:" ? "downloaded whole: " : "not in place: ") + line.section(' ', 1));
            }
            m_otaSaid << line;
        }
    }
}

/* (Shown on the first screen as well, as what Megler is at: status.) */
void Library::onOtaProgress()
{
    QVariantMap a, s, d;
    a["version"] = m_otaVersion;
    s["done"] = megabytes(m_otaToCome ? double(m_otaCame) : double(QFileInfo(m_otaFile + ".part").size()));
    s["total"] = megabytes(m_otaToCome ? m_otaToCome : m_otaSize);
    m_otaState = tf("ota.summary.downloading", a) + ": " + tf("common.sizeOf", s);
    if (m_otaPut >= 0) {
        d["percent"] = m_otaPut;
        m_otaState = tf("ota.delta.assembling", d);
    } else if (m_otaToCome) {
        d["size"] = megabytes(m_otaToCome);
        d["full"] = megabytes(m_otaSize);
        m_otaState += ". " + tf("ota.delta.part", d);
    }
    emit otaChanged();
    emit statusChanged();
}

void Library::onOtaDownloaded(int code, QProcess::ExitStatus status)
{
    onOtaSays();
    QString said = (m_otaSaid.join("\n") + "\n" + QString::fromUtf8(m_otaRead)).trimmed();
    m_otaProc->deleteLater();
    m_otaProc = 0;
    if (m_otaTimer) m_otaTimer->stop();
    emit statusChanged();
    QVariantMap a;
    a["version"] = m_otaVersion;
    if (status != QProcess::NormalExit || code != 0) {
        QFile::remove(m_otaFile + ".part");
        QFile::remove(m_otaFile + ".part.new");
        putInPlaceFoldersGone();
        if (m_otaStopped) {
            m_otaState = tf("ota.summary.stopped", a);
            log("library: updates: " + m_otaState);
            emit otaChanged();
        } else if (m_otaRoom.size() == 3) {
            a["free"] = megabytes(m_otaRoom[1].toDouble());
            a["needed"] = megabytes(m_otaRoom[2].toDouble());
            otaFailed(tf("bb10.ota.noRoom", a));
        } else {
            otaFailed(said.isEmpty() ? QString("fetch %1").arg(code) : said.section('\n', -1).remove(QRegExp("^fetch: ")));
        }
        return;
    }
    log("library: updates: " + said);
    const bool files = QFile::exists(m_putFrom + "/files.txt");
    if (!files) {
        QFile::remove(m_otaFile);
        QFile::rename(m_otaFile + ".part", m_otaFile);
    }
    m_otaState = tf("ota.summary.installing", a);
    emit otaChanged();
    log("library: updates: Megler " + m_otaVersion + (files ? " downloaded, its files to be put in place" : " downloaded, installing"));
    if (files) queue("put-in-place", m_putFrom);
    else queue("self-install", m_otaFile);
}

/*
 * A newer Megler's files that were being put in this one's place as the phone was switched off, or Megler ended: gone on with before anything else (true), then Megler starts again. What is there of
 * another update -- a Megler was installed by a cable meanwhile -- goes.
 */
bool Library::putInPlaceLeft()
{
    foreach (const QString &folder, putInPlaceFolders()) {
        QFile f(folder + "/files.txt");
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QString from = QString::fromUtf8(f.readLine()).trimmed(), to = QString::fromUtf8(f.readLine()).trimmed();
        if (from != "from " + version() || !to.startsWith("to ")) continue;
        log("library: updates: the files of Megler " + to.mid(3) + " were not all put in place: gone on with");
        m_putFrom = folder;
        return true;
    }
    putInPlaceFoldersGone();
    return false;
}

/*
 * The library's own part of the package, as tools/build-library-qnx.sh sums it up: its program, its pages, its script. Most updates of Megler change the player and the Android root alone.
 */
static QString libraryForm()
{
    QFile f(installedPackage() + "/library.form");
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}

/*
 * The new Megler's files are in place. Where the library is what it was this process goes on as the new one's: what a start does first is done now, and the apps are updated. Else it ends, and its user opens
 * Megler again, as after BlackBerry 10's installer had it. It cannot open itself: BB10 ends with an app whatever that has started -- a process of root's in a session of its own, too --, and a program that
 * takes the place of the app's in its process, execv (the Leap, 2026-12-28).
 */
void Library::putInPlace()
{
    QVariantMap a;
    const bool same = !m_form.isEmpty() && m_form == libraryForm();
    tellVersion();
    a["version"] = version();
    a["suffix"] = "BB10";
    a["time"] = QDateTime::currentDateTimeUtc().toString("hh:mm");
    m_otaUrl.clear();
    m_otaState = tf(same ? "ota.summary.newest" : "ota.summary.installed", a);
    log("library: updates: Megler " + version() + (same ? " is in place: the library is what it was, and goes on" : " is in place: Megler is to be opened again"));
    emit otaChanged();
    if (same) {
        queue("android-root", "-");
        queue("bundled", "-");
        queue("inbox", "-");
        return;
    }
    if (!m_front) {
        QCoreApplication::instance()->quit();
        return;
    }
    bb::system::SystemDialog *d = new bb::system::SystemDialog(t("common.ok"), this);
    d->setTitle("Megler");
    d->setBody(m_otaState);
    connect(d, SIGNAL(finished(bb::system::SystemUiResult::Type)), QCoreApplication::instance(), SLOT(quit()));
    d->show();
}

void Library::readForm() { m_form = libraryForm(); }

/* ------------------------------------------------------------------------------------------------------- Update All */

int Library::outdated() const
{
    int n = 0;
    /* (What an update of Megler leaves to be done is done by itself, and is asked of nobody, unless it was put off: afterUpdateStart.) */
    if (!m_afterUpdateOff && setting("megler.afterUpdate.done") != version()) return 0;
    foreach (const QVariant &v, m_apps) {
        QVariantMap a = v.toMap();
        if (!a.value("home").toBool()) continue;
        /* (".home" is "<version name> <Megler that made it>"; a version name may have spaces -- Calculator's "10.0 (1037890124)".) */
        QString made = a.value("homeVersion").toString().section(' ', -1, -1);
        if (made != version()) n++;
    }
    return n;
}

void Library::updateAll()
{
    foreach (const QVariant &v, m_apps) {
        QVariantMap a = v.toMap();
        QString pkg = a.value("package").toString();
        /* (Not the one being made this moment, by the update that begins by itself: those behind it are in the queue once, and it was made twice.) */
        if (m_proc && m_current.what == "home" && m_current.arg == pkg) continue;
        if (a.value("home").toBool() && a.value("homeVersion").toString().section(' ', -1, -1) != version()) installHome(pkg);
    }
}

/* ------------------------------------------------------------------------------------------- In the Background */

void Library::setBackground(const QString &package, const QString &value)
{
    setSetting(package.isEmpty() ? QString("megler.background") : "app." + package + ".background", value);
    QString megler = setting("megler.background");
    foreach (const QVariant &v, m_apps) {
        QVariantMap a = v.toMap();
        QString pkg = a.value("package").toString();
        if (!a.value("home").toBool() || (!package.isEmpty() && pkg != package)) continue;
        QString own = setting("app." + pkg + ".background");
        bool wanted = (own.isEmpty() ? megler : own) == "rest";
        bool made = QFile::exists(sharedPath("library/" + pkg + ".background"));
        if (wanted != made) {
            log("library: " + pkg + " is made again to " + (wanted ? "rest" : "keep running") + " in the background");
            installHome(pkg);
        }
    }
}

/* --------------------------------------------------------------------------------- the phone's text messages and calls */

bool Library::phoneWanted(const QString &package) const
{
    QFile f(sharedPath("library/" + package + ".json"));
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray report = f.readAll();
    return report.contains("\"android.permission.RECEIVE_SMS\"") || report.contains("\"android.permission.READ_SMS\"") || report.contains("\"smsRetriever\":true") ||
           report.contains("\"android.permission.READ_CALL_LOG\"");
}

void Library::setPhone(const QString &package, bool on)
{
    setSetting("app." + package + ".phone", on ? "on" : "");
    foreach (const QVariant &v, m_apps) {
        QVariantMap a = v.toMap();
        if (a.value("package").toString() != package || !a.value("home").toBool()) continue;
        log("library: " + package + " is made again " + (on ? "with" : "without") + " the phone's text messages and calls");
        installHome(package);
    }
}

/* --------------------------------------------------------------------------------------------------- storage sizes */

static QString bytesInWords(qulonglong n)
{
    if (n < 1024) return QString("%1 B").arg(n);
    if (n < 1024 * 1024) return QString("%1 KB").arg(n / 1024.0, 0, 'f', 1);
    if (n < 1024ull * 1024 * 1024) return QString("%1 MB").arg(n / 1048576.0, 0, 'f', 1);
    return QString("%1 GB").arg(n / 1073741824.0, 0, 'f', 2);
}

QString Library::inWords(double bytes) const { return bytesInWords((qulonglong)bytes); }

/* An app's cache by its own measure, in bytes; `measured`, where given, says whether it ever measured itself. */
qint64 Library::cacheOf(const QString &package, bool *measured) const
{
    QFile f(sharedPath("storage/apps/" + package + "/storage.txt"));
    qint64 n = 0;
    if (measured) *measured = false;
    if (!f.open(QIODevice::ReadOnly)) return 0;
    foreach (const QString &raw, QString::fromUtf8(f.readAll()).split('\n')) {
        QString line = raw.trimmed();
        if (line.startsWith("cache=")) n = line.mid(6).toLongLong();
        else if (line.startsWith("time=") && measured) *measured = line.mid(5).toLongLong() > 0;
    }
    return n;
}


/*
 * What the app itself measured (the core's run/mg_storage_use.c: some time after its start, and as it goes out of sight) and
 * left in the shared storage: storage/apps/<package>/storage.txt, its time in milliseconds since 1970. An app that has not
 * run since a Megler that had the player measure (apps/<package>/storage.txt, its time in words) has that one.
 */
QVariantMap Library::storageSizes(const QString &package) const
{
    QVariantMap out;
    out["at"] = QString();
    if (package.isEmpty()) return out;
    QFile f(sharedPath("storage/apps/" + package + "/storage.txt"));
    bool recorded = f.open(QIODevice::ReadOnly);
    if (!recorded) {
        f.setFileName(sharedPath("apps/" + package + "/storage.txt"));
        recorded = f.open(QIODevice::ReadOnly);
    }
    qulonglong code = 0, data = 0, cache = 0;
    bool hasCode = false, hasData = false, hasCache = false;
    if (recorded) {
        foreach (const QString &raw, QString::fromUtf8(f.readAll()).split('\n')) {
            QString line = raw.trimmed();
            if (line.startsWith("code=")) { code = line.mid(5).toULongLong(); hasCode = true; }
            else if (line.startsWith("data=")) { data = line.mid(5).toULongLong(); hasData = true; }
            else if (line.startsWith("cache=")) { cache = line.mid(6).toULongLong(); hasCache = true; }
            else if (line.startsWith("at=")) out["at"] = line.mid(3);
            else if (line.startsWith("time=")) out["at"] = QDateTime::fromMSecsSinceEpoch(line.mid(5).toLongLong()).toString("yyyy-MM-dd hh:mm");
        }
    } else {
        /* (An app that has not run yet has no record: its APK is its App size, and it has no user data or cache yet.) */
        QFileInfo apk(sharedPath("apks/" + package + ".apk"));
        if (!apk.exists()) return out;
        code = (qulonglong)apk.size();
        hasCode = hasData = hasCache = true;
    }
    /* (What Clear Storage or Clear Cache asked for goes at the app's next start: the page counts it as gone at once.) */
    if (QFile::exists(sharedPath("storage/clear-data/" + package))) { data = 0; hasData = true; }
    if (QFile::exists(sharedPath("storage/clear-cache/" + package))) { cache = 0; hasCache = true; }
    if (hasCode) out["app"] = bytesInWords(code);
    if (hasData) out["data"] = bytesInWords(data);
    if (hasCache) out["cache"] = bytesInWords(cache);
    if (hasCode || hasData || hasCache) out["total"] = bytesInWords(code + data + cache);
    return out;
}

/* -------------------------------------------------------------------------------------------- After a Megler Update */

/*
 * Update All by itself, once for each new Megler, as the W10M shell's shell/AfterUpdate.h does: an app's BAR carries the
 * Megler that made it, so an update of Megler leaves every app as it was until Update All makes it again. At the first
 * start of a new version that finds apps to update (after the library has read its inbox), the outdated apps are made
 * again -- all of them, or only those the testers' list names (update-after.txt of the shared folder, one Android package
 * a line), as Settings, After a Megler Update, says; not chosen, the list where it is there, else all. Written down as done
 * once the steps have ended; a start that finds it not done (Megler closed in the middle) begins again. Not while the
 * battery is under 20% and the phone is not charging: BlackBerry's installer replacing an app as the phone runs flat can
 * leave it broken; the next start tries again.
 */
QString Library::afterUpdateList() const { return sharedPath("update-after.txt"); }

static QStringList listedApps(const QString &path)
{
    QStringList out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return out;
    foreach (const QString &raw, QString::fromUtf8(f.readAll()).split('\n')) {
        QString line = raw.trimmed();
        if (!line.isEmpty() && !line.startsWith('#')) out << line;
    }
    return out;
}

QString Library::afterUpdateListState() const
{
    if (!QFile::exists(afterUpdateList())) return "none";
    return listedApps(afterUpdateList()).isEmpty() ? "empty" : "";
}

void Library::afterUpdateStart()
{
    if (m_afterUpdate || setting("megler.afterUpdate.done") == version()) return;
    QString scope = setting("megler.afterUpdate");
    bool listed = scope == "listed" || (scope.isEmpty() && QFile::exists(afterUpdateList()));
    QStringList list = listed ? listedApps(afterUpdateList()) : QStringList();
    QStringList todo;
    foreach (const QVariant &v, m_apps) {
        QVariantMap a = v.toMap();
        QString pkg = a.value("package").toString();
        if (!a.value("home").toBool() || a.value("homeVersion").toString().section(' ', -1, -1) == version()) continue;
        if (listed && !list.contains(pkg)) continue;
        todo << pkg;
    }
    if (todo.isEmpty()) {
        setSetting("megler.afterUpdate.done", version());
        return;
    }
    bb::device::BatteryInfo battery;
    if (battery.level() < 20 && battery.chargingState() != bb::device::BatteryChargingState::Charging &&
        battery.chargingState() != bb::device::BatteryChargingState::Full) {
        log(QString("library: after the update: %1 app(s) to update, but the battery is at %2% and not charging: at a later start").arg(todo.size()).arg(battery.level()));
        m_afterUpdateOff = true;
        emit appsChanged();
        return;
    }
    log(QString("library: after the update to %1: %2 app(s) to be looked at (%3): %4").arg(version()).arg(todo.size()).arg(listed ? "the listed ones" : "all").arg(todo.join(" ")));
    m_afterUpdate = true;
    m_afterUpdateApps = todo;
    queue("home-same", todo.join(" "));
}

/* Of those, the ones whose BAR is of the form it had are done with it (megler-lib.sh, home-same: 5 s for 25 apps, where each by itself took 3); the others are made again. */
void Library::afterUpdateSame(const QString &said)
{
    QStringList again = m_afterUpdateApps;
    foreach (const QString &line, said.split('\n')) if (line.startsWith("same: ")) again.removeAll(line.mid(6).trimmed());
    log(QString("library: after the update: %1 app(s) have all of it with the new player, %2 made again").arg(m_afterUpdateApps.size() - again.size()).arg(again.size()));
    m_afterUpdateApps.clear();
    foreach (const QString &pkg, again) installHome(pkg);
}

void Library::probe() { queue("probe", "-"); }

void Library::dataZip(const QString &package, const QString &zip, const QString &mode, const QString &folder)
{
    QString what = mode == "sdcard" ? "sdcard-zip" : mode == "remove" ? "sdcard-remove" : "data-zip";
    queue(what, package + "|" + zip + "|" + folder);
}
