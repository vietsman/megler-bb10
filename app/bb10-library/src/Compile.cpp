/*
 * The apps' code compiled ahead of time (ART), as Android compiles an app when it installs it and the W10M shell has each app's
 * package do out of sight (megler-w10m ui/SeparateApps.cpp, player/PlayService.cpp). Without it an app's code is interpreted, and
 * compiled as it runs only where it runs often: Play Store's first page came after 27 s on the Leap, and after 5 with its code
 * compiled, which takes 90 s once.
 *
 * On BlackBerry 10 an app's own process cannot be had for that: a card of its BAR lives as long as who asked, and its data is its
 * sandbox's alone. So this app runs the player's --compile itself (player.c), below everything else, and the code is kept in Megler's
 * shared folder, aot/<package>, where the app's process takes it from. Those of the home screen that have none for this Megler and this APK, the ones used last first: when the
 * library has nothing else to do, and with it in the background too. An app that is open is compiled too, and has its new code from its next start on (app/bb10/aot.c); while one is in front of
 * its user no compile begins (inFront below), and one that has begun stands still, or ends where the phone has not the memory for both, to be gone on with after it.
 *
 * An app that has no code at all, just installed as a rule or updated, has it made twice: light first, quickened and verified alone, which is there in half the time and is what its start gains most
 * by (its DEX files need not be inflated into memory each time), and then the whole, for which the first is no lost work: what the verifier found is taken.
 *
 * Two at a time, where the phone has the memory: one thread does much of what a compile is once it takes the code of the last one (docs/ART-PLAN.md), and waits for the flash.
 */
#include "Library.hpp"

#include <bb/device/BatteryChargingState>
#include <bb/device/BatteryInfo>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

static QString sharedPath(const QString &rel) { return QString("/accounts/1000/shared/misc/megler/") + rel; }
static QString player() { return QDir::currentPath() + "/app/native/megler-player"; }

static QString text(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}

static void textTo(const QString &path, const QString &said)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(said.toUtf8());
}

/*
 * What an app's code is of: the Android root, whose runtime and framework it is compiled with, and its APK, by its size and time; and a number, to be raised where this Megler would
 * compile otherwise than the one before. (It was this Megler's version: after each update every app was looked at again, 2 to 3 s each and the flash busy with it.)
 */
enum { COMPILE_FORM = 1 };
QString Library::codeOf(const QString &package) const
{
    const QFileInfo apk(sharedPath("apks/" + package + ".apk"));
    return QString("%1 %2 %3 %4").arg((int)COMPILE_FORM).arg(text(sharedPath("android/.megler-stamp"))).arg(apk.size()).arg(apk.lastModified().toMSecsSinceEpoch() / 1000);
}

static QString made(const QString &package) { return text(sharedPath("aot/" + package + "/made")); }
/* What its light code is of, or was tried for (above). */
static QString lightFile(const QString &package) { return sharedPath("aot/" + package + ".light"); }

/* The data folder of a compile's process, which goes with it: a name of its own for each, as the last one's is still being taken away while the next begins. */
static QString compileFolder(int which) { return sharedPath(QString("aot/work%1-%2").arg(which).arg(QDateTime::currentMSecsSinceEpoch(), 0, 36)); }
static void takeAway(const QString &folder) { QProcess::startDetached("rm", QStringList() << "-rf" << folder); }

/*
 * What the core finds of the system's libraries and the WebView's as it first loads them is one Megler's own (aot/ld-cache), and made by the first process that compiles, 15 to 19 s:
 * once for each Megler, though no app's code is to be made. Which Megler's are there.
 */
static QString recordsOf() { return text(sharedPath("aot/records.txt")); }

/*
 * An app says itself that it is to be compiled, though it has code (aot/<package>.wanted, core/src/artvm/mg_artvm.c): what it runs on this phone was noted
 * at its first starts, and compiled by that it starts sooner than by what its APK says of it.
 */
static bool wanted(const QString &package) { return QFile::exists(sharedPath("aot/" + package + ".wanted")); }

/*
 * The app in front of its user, as the players say it (app/bb10/player.c, in_front: it holds a lock on this file, which has its name); empty where there is none.
 * A compile beside it would have the flash and the memory it needs: it waits, and one under way sees to that itself (player_compile_rests; exit 6: it ended of it).
 */
static QString inFront()
{
    char name[256];
    struct flock l;
    int n = 0;
    const int fd = open(sharedPath("aot/in-front.lock").toUtf8().constData(), O_RDWR);
    if (fd < 0) return QString();
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    const bool held = fcntl(fd, F_GETLK, &l) == 0 && l.l_type != F_UNLCK;
    if (held) n = read(fd, name, sizeof(name));
    close(fd);
    return !held ? QString() : n > 0 ? QString::fromUtf8(name, n) : QString("an app");
}

/* An app came onto the home screen as another asked, an app store as a rule: whoever waits in its page for it is not in the way of its compile. */
void Library::installedFor(const QString &package)
{
    const QString by = inFront();
    if (by.isEmpty()) return;
    m_askedBy[package] = by;
}

/* When the app was used last, by its log; one that has had no code at all is new as a rule, and its user about to open it: as if used when it came. */
static qint64 usedLast(const QString &package)
{
    const QFileInfo log(sharedPath("logs/" + package + ".log")), apk(sharedPath("apks/" + package + ".apk"));
    const qint64 used = log.exists() ? log.lastModified().toMSecsSinceEpoch() : 0;
    return made(package).isEmpty() && apk.exists() ? qMax(used, apk.lastModified().toMSecsSinceEpoch()) : used;
}

int Library::compilesNow() const
{
    int n = 0;
    for (int i = 0; i < COMPILES; i++) n += m_compiles[i].process != 0;
    return n;
}

int Library::compileOf(const QObject *process) const
{
    for (int i = 0; i < COMPILES; i++)
        if (process && m_compiles[i].process == process) return i;
    return -1;
}

bool Library::compiling(const QString &package) const
{
    for (int i = 0; i < COMPILES; i++)
        if (m_compiles[i].process && m_compiles[i].package == package) return true;
    return false;
}

/*
 * What an app's compile takes of the phone's memory at the most, as far as it can be told: 240 MB and its largest file of code (core/src/artvm/mg_aot.c), which it had from its last
 * compile; one that has none yet, at the most as much as its APK and splits have.
 */
static qint64 compileNeeds(const QString &package)
{
    qint64 code = 0;
    foreach (const QFileInfo &f, QDir(sharedPath("aot/" + package + "/dalvik-cache/arm")).entryInfoList(QStringList() << "*.dex" << "*.before", QDir::Files)) code = qMax(code, f.size());
    if (!code) {
        const QString apk = sharedPath("apks/" + package + ".apk");
        code = QFileInfo(apk).size();
        foreach (const QFileInfo &f, QDir(apk + ".splits").entryInfoList(QDir::Files)) code += f.size();
    }
    return (qint64(240) << 20) + code;
}

/* Whether the phone has the memory for the app's compile beside the one under way, which has its own still to take if it has just begun: BB10 ends apps once less than 150 MB are free. */
bool Library::roomForAnother(const QString &package) const
{
    struct stat64 memory;
    qint64 more = compileNeeds(package) + (qint64(220) << 20);
    for (int i = 0; i < COMPILES; i++)
        if (m_compiles[i].process) more += m_compiles[i].since.elapsed() < 30000 ? m_compiles[i].needs : m_compiles[i].needs / 3;
    return stat64("/proc", &memory) == 0 && qint64(memory.st_size) >= more;
}

/*
 * Whether an app's first code is to be made before the whole: it has none for this very APK, the framework aside -- a compile after an update of Megler's takes what it can of the code there is, in a third of
 * the time, and that is not to be put away for less.
 */
bool Library::lightFirst(const QString &package) const
{
    const QString code = codeOf(package), was = made(package);
    if (text(lightFile(package)) == code) return false;
    return was.isEmpty() || was.section(' ', -2) != code.section(' ', -2);
}

/* The apps of the home screen without it, put in the queue: at the library's start, and as it has nothing else to do. */
void Library::compileMissing()
{
    QMultiMap<qint64, QString> first, none, other;
    foreach (const QVariant &v, m_apps) {
        const QVariantMap a = v.toMap();
        const QString pkg = a.value("package").toString();
        if (!a.value("home").toBool() || compiling(pkg) || m_notCompiled.contains(pkg)) continue;
        if (made(pkg) != codeOf(pkg)) (lightFirst(pkg) ? first : none).insert(-usedLast(pkg), pkg);
        else if (wanted(pkg)) other.insert(-usedLast(pkg), pkg);
    }
    /* (Those that have code and would start sooner with other after the ones that have none; and before all of them those that have none of any kind.) */
    m_toCompile = QStringList(first.values()) + QStringList(none.values()) + QStringList(other.values());
    if (m_toCompile.isEmpty() && !compilesNow() && recordsOf() != version()) {
        foreach (const QVariant &v, m_apps) {
            const QVariantMap a = v.toMap();
            if (!a.value("home").toBool() || m_notCompiled.contains(a.value("package").toString())) continue;
            m_toCompile << a.value("package").toString();
            break;
        }
    }
    compileNext();
}

static qint64 freeSpace()
{
    struct statvfs v;
    return statvfs(sharedPath("aot").toUtf8().constData(), &v) == 0 ? qint64(v.f_bavail) * v.f_frsize : 0;
}

/*
 * How often the compile of this very code has failed. It was asked for once: Play Store's failed on a Passport whose user was just making room, and it had no code from then on (2026-12-28). The
 * flash may have been full, or what the app noted of itself broken, which the core drops as a compile by it fails; so it is tried three times.
 */
enum { FAILS_MOST = 3 };
static QString failsFile(const QString &package) { return sharedPath("aot/" + package + ".failed"); }
int Library::failed(const QString &package, bool once) const
{
    const QString was = text(failsFile(package)), code = codeOf(package);
    int n = was.section('|', 0, 0) == code ? was.section('|', 1, 1).toInt() : 0;
    if (once) textTo(failsFile(package), code + "|" + QString::number(++n));
    return n;
}

/*
 * Whether an app is to be compiled in the folder its code is in: where it has code that stays, and is looked through for this Megler's records alone; and where the flash has no room for the code
 * there is and as much again beside it.
 */
bool Library::inPlace(const QString &package) const
{
    if (made(package) == codeOf(package) && !wanted(package)) return true;
    qint64 code = 0;
    foreach (const QFileInfo &f, QDir(sharedPath("aot/" + package + "/dalvik-cache/arm")).entryInfoList(QDir::Files)) code += f.size();
    return code > 0 && freeSpace() < code + (qint64(350) << 20);
}

/* What was compiled for apps that Megler has no more goes, and what a Megler that was closed in the middle left. */
void Library::clearCompiled() const
{
    foreach (const QString &name, QDir(sharedPath("aot")).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString pkg = name.endsWith(".next") ? name.left(name.length() - 5) : name;
        const bool code = QFile::exists(sharedPath("aot/" + name + "/lock")) && pkg.contains('.');
        if (name.startsWith("work")) takeAway(sharedPath("aot/" + name));
        else if (code && !QFile::exists(sharedPath("apks/" + pkg + ".apk"))) {
            log("library: compile: " + pkg + " is not in Megler any more: its code goes");
            takeAway(sharedPath("aot/" + name));
        }
    }
}

void Library::compileNext()
{
    const int now = compilesNow();
    if (now == COMPILES || m_proc || !m_queue.isEmpty() || m_toCompile.isEmpty()) return;
    /* (Not beside this Megler's first, whose finds are every app's.) */
    if (now && (recordsOf() != version() || !roomForAnother(m_toCompile.first()))) return;
    bb::device::BatteryInfo battery;
    if (battery.level() < 20 && battery.chargingState() != bb::device::BatteryChargingState::Charging && battery.chargingState() != bb::device::BatteryChargingState::Full) {
        log(QString("library: compile: the battery is at %1% and not charging: later").arg(battery.level()));
        QTimer::singleShot(600000, this, SLOT(compileNext()));
        return;
    }
    /*
     * (Some minutes at it warm the phone, on its charger all the more, and at 42 degrees of its battery the processor goes at half its speed, for every app: TikTok Lite showed 15 to 21
     * pictures a second then, not 28 to 30. So the next app's turn is after a rest; but for one that has no code yet, just installed as a rule, which its user is about to open, and for this Megler's first, which finds what every app's start would.)
     */
    if (battery.temperature() >= (made(m_toCompile.first()).isEmpty() || recordsOf() != version() ? 48 : m_compileRests ? 40 : 43)) {
        if (!m_compileRests) log(QString("library: compile: the battery is at %1 degrees: %2 to be compiled once it is under 40").arg(battery.temperature()).arg(m_toCompile.size()));
        m_compileRests = true;
        m_compileWait->start(60000);
        return;
    }
    m_compileRests = false;
    /* (The code of a large app is 50 to 150 MB, and BlackBerry 10 itself wants some room.) */
    if (freeSpace() < (qint64(250) << 20)) {
        log(QString("library: compile: %1 MB are free on the flash, too few: later").arg(freeSpace() >> 20));
        m_compileWait->start(600000);
        return;
    }
    const QString front = inFront();
    if (!front.isEmpty() && !m_front && m_askedBy.value(m_toCompile.first()) != front) {
        if (m_compileWaitsFor != front) log(QString("library: compile: %1 is in front: %2 to be compiled after it").arg(front).arg(m_toCompile.size()));
        m_compileWaitsFor = front;
        m_compileWait->start(5000);
        return;
    }
    m_compileWaitsFor.clear();
    /*
     * One that has code, and asked for other by what it ran here, is not begun as Megler has just come to the screen: an app is opened from here as a rule, that one
     * as likely as any, and it would find its code taken apart. After half a minute, then.
     */
    if (m_frontFor.elapsed() < 30000 && made(m_toCompile.first()) == codeOf(m_toCompile.first()) && wanted(m_toCompile.first())) {
        m_compileWait->start(int(30500 - m_frontFor.elapsed()));
        return;
    }
    const QString pkg = m_toCompile.takeFirst();
    if (!app(pkg).value("home").toBool() || (made(pkg) == codeOf(pkg) && !wanted(pkg) && recordsOf() == version())) {
        compileNext();
        return;
    }
    const int which = m_compiles[0].process ? 1 : 0;
    Compile &c = m_compiles[which];
    static bool looked = false;
    if (!looked) clearCompiled();
    looked = true;
    c.folder = compileFolder(which);
    const QString apk = sharedPath("apks/" + pkg + ".apk");
    QStringList args;
    args << apk;
    if (QFileInfo(apk + ".splits").isDir()) args << "--splits" << apk + ".splits";
    args << "--data" << c.folder << "--root" << sharedPath("android") << "--compile";
    /* (Beside the one that asked for it, and waits; not beside one that only seems to be in front while Megler is: player_other_in_front sees to that.) */
    if (!front.isEmpty() && m_askedBy.value(pkg) == front) args << "--beside" << front;
    if (!m_toCompile.isEmpty() || now) args << "--more";
    if (now) args << "--second";
    c.light = lightFirst(pkg);
    if (c.light) args << "--light";
    if (inPlace(pkg)) args << "--in-place";
    c.package = pkg;
    c.percent = -1;
    c.needs = compileNeeds(pkg);
    c.since.start();
    c.process = new QProcess(this);
    c.process->setProcessChannelMode(QProcess::MergedChannels);
    connect(c.process, SIGNAL(readyRead()), this, SLOT(onCompileOutput()));
    connect(c.process, SIGNAL(finished(int, QProcess::ExitStatus)), this, SLOT(onCompiled(int, QProcess::ExitStatus)));
    log(QString("library: compile %1%2 (%3 more after it%4)").arg(pkg).arg(c.light ? ", its first code" : "").arg(m_toCompile.size()).arg(now ? QString("; beside %1").arg(m_compiles[1 - which].package) : QString()));
    nothingOfOurs();
    c.process->start(player(), args);
    emit statusChanged();
    if (!now) compileNext();
}

void Library::onCompileOutput() { readCompile(compileOf(sender())); }

void Library::readCompile(int which)
{
    while (which >= 0 && m_compiles[which].process && m_compiles[which].process->canReadLine()) {
        const QString line = QString::fromUtf8(m_compiles[which].process->readLine()).trimmed();
        if (line.startsWith("step: compile ")) {
            m_compiles[which].percent = line.section(' ', -1, -1).toInt();
            emit statusChanged();
        } else if (!line.isEmpty()) {
            log("  " + m_compiles[which].package + ": " + line);
        }
    }
}

void Library::onCompiled(int code, QProcess::ExitStatus status)
{
    const int which = compileOf(sender());
    if (which < 0) return;
    readCompile(which);
    const QString pkg = m_compiles[which].package;
    m_compiles[which].process->deleteLater();
    m_compiles[which].process = 0;
    log(QString("library: compile %1: %2").arg(pkg, status != QProcess::NormalExit ? QString("its process ended") : code == 0 ? QString("done") : code == 3 ? QString("later") : code == 6 ? QString("an app is in front: after it")
                                                                                                                                  : QString("ended with %1").arg(code)));
    takeAway(m_compiles[which].folder);
    /* (The code an app had until now: aot.c's player_code_put.) */
    foreach (const QString &old, QDir(sharedPath("aot")).entryList(QStringList() << "work-*", QDir::Dirs)) takeAway(sharedPath("aot/" + old));
    if (status == QProcess::NormalExit && code == 1) log(QString("library: compile %1: failed, %2 MB free on the flash").arg(pkg).arg(freeSpace() >> 20));
    if (status == QProcess::NormalExit && m_compiles[which].light && (code == 0 || code == 1)) {
        /* (Its first code is there, or cannot be made: the whole is next, behind the other apps' first.) */
        textTo(lightFile(pkg), codeOf(pkg));
        int at = 0;
        while (at < m_toCompile.size() && lightFirst(m_toCompile.at(at))) at++;
        if (!m_toCompile.contains(pkg)) m_toCompile.insert(at, pkg);
        m_askedBy.remove(pkg);
    } else if (status == QProcess::NormalExit && (code == 0 || code == 4 || (code == 1 && failed(pkg, true) >= FAILS_MOST))) {
        /* (Compiled; or it cannot be: not tried again until the app or Megler is another.) */
        if (code != 1) QFile::remove(failsFile(pkg));
        /* (An app without code of its own has no such folder, and was asked for at every look.) */
        QDir().mkpath(sharedPath("aot/" + pkg));
        textTo(sharedPath("aot/" + pkg + "/made"), codeOf(pkg));
        textTo(sharedPath("aot/records.txt"), version());
        QFile::remove(sharedPath("aot/" + pkg + ".wanted"));
        m_askedBy.remove(pkg);
    } else if (status == QProcess::NormalExit && code == 6) {
        if (!m_toCompile.contains(pkg)) m_toCompile.prepend(pkg);
    } else {
        /* (It is being compiled already, or runs, or the process was ended, or the compile failed: once more in a while.) */
        if (!m_notCompiled.contains(pkg)) m_notCompiled << pkg;
        QTimer::singleShot(code == 1 ? 600000 : 120000, this, SLOT(compileAgain()));
    }
    emit statusChanged();
    emit appsChanged();
    compileNext();
}

void Library::compileAgain()
{
    m_notCompiled.clear();
    compileMissing();
}

/* Megler on the screen, for the compiles under way (app/bb10/aot.c, player_other_in_front). */
static void frontLock(bool now)
{
    static int fd = -1;
    struct flock l;
    if (fd < 0) fd = open(sharedPath("aot/library-front.lock").toUtf8().constData(), O_RDWR | O_CREAT, 0664);
    if (fd < 0) return;
    memset(&l, 0, sizeof(l));
    l.l_type = now ? F_WRLCK : F_UNLCK;
    l.l_whence = SEEK_SET;
    fcntl(fd, F_SETLK, &l);
}

/* (An app that is stopped before it could say that it is not in front any more still holds its lock: the library on the screen knows better.) */
void Library::onFront()
{
    m_front = true;
    frontLock(true);
    m_frontFor.start();
    handedOver();
    if (m_compileWait->isActive()) {
        m_compileWait->stop();
        compileNext();
    }
    pushLook();
}

void Library::onBehind()
{
    m_front = false;
    frontLock(false);
}

/* The library is closed: the compile ends with it, by its own hand -- one that is killed counts as one that failed. */
void Library::compileLeave()
{
    /*
     * The step under way is left to itself: QProcess's destructor ends its process and waits for it. The system closes Megler to put a new one in its
     * place (its own update, or the kit's) while a step may be waiting for that same installer.
     */
    if (m_proc) {
        disconnect(m_proc, 0, this, 0);
        m_proc->setParent(0);
        m_proc = 0;
    }
    for (int i = 0; i < COMPILES; i++) {
        if (!m_compiles[i].process) continue;
        disconnect(m_compiles[i].process, 0, this, 0);
        m_compiles[i].process->terminate();
    }
    for (int i = 0; i < COMPILES; i++)
        if (m_compiles[i].process) m_compiles[i].process->waitForFinished(1500);
}

QString Library::compileStatus() const
{
    QVariantMap args;
    QStringList names;
    QString s;
    int percent = 0;
    for (int i = 0; i < COMPILES; i++) {
        if (!m_compiles[i].process) continue;
        const QString label = app(m_compiles[i].package).value("label").toString();
        names << (label.isEmpty() ? m_compiles[i].package : label);
        percent += qMax(m_compiles[i].percent, 0);
    }
    if (names.isEmpty()) return QString();
    percent /= names.size();
    args["app"] = names.join(", ");
    args["percent"] = percent;
    s = tf(percent > 0 ? "library.compiling.percent" : "library.compiling", args);
    if (!m_toCompile.isEmpty()) s += " " + tn("library.compiling.waiting", m_toCompile.size(), QVariantMap());
    return s;
}

QString Library::busyApp() const
{
    if (!m_status.isEmpty()) return app(m_current.arg).isEmpty() ? QString() : m_current.arg;
    if (otaRuns()) return QString();
    QString pkg;
    for (int i = 0; i < COMPILES; i++) {
        if (!m_compiles[i].process) continue;
        if (!pkg.isEmpty()) return QString();
        pkg = m_compiles[i].package;
    }
    return pkg;
}
