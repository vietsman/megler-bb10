/*
 * The notifications of apps that are closed (docs/PUSH-BB10.md): Megler Notifications, a program of BlackBerry 10's own without a window (app/bb10-push), which the library brings in its
 * package (megler-push.bar) and puts on the phone once its user has said yes; BlackBerry 10 then asks for its two permissions as it is opened, once. From then on the phone starts it as it is
 * switched on. It has the apps' chats in the Hub too (megler.hub=off: not). Megler's setting megler.push says on or off, "" that nobody has been asked; app.<package>.push=off, that an app's messages wait until it is opened.
 */
#include "Library.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTimer>

#include <bb/system/InvokeManager>
#include <bb/system/InvokeReplyError>
#include <bb/system/InvokeRequest>
#include <bb/system/InvokeTargetReply>
#include <bb/system/SystemDialog>

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static QString sharedPath(const QString &rel) { return QString("/accounts/1000/shared/misc/megler/") + rel; }
static QString package() { return QDir::currentPath() + "/app/native/megler-push.bar"; }

/* It holds a lock as long as it runs. */
static bool pushRuns()
{
    struct flock l;
    bool held;
    const int fd = ::open(sharedPath("push/push.lock").toUtf8().constData(), O_RDWR);
    if (fd < 0) return false;
    memset(&l, 0, sizeof(l));
    l.l_type = F_WRLCK;
    l.l_whence = SEEK_SET;
    held = fcntl(fd, F_GETLK, &l) == 0 && l.l_type != F_UNLCK;
    ::close(fd);
    return held;
}

/* Once a start, when all else is done, and the question as Megler is in front. (Before Google Play services have had a number of Google's for the phone, nobody could send it anything: not asked then.) */
void Library::pushLook()
{
    if (m_pushLooked || m_proc || !m_queue.isEmpty() || (!m_front && setting("megler.push").isEmpty())) return;
    m_pushLooked = true;
    if (!QFile::exists(package()) || !QFile::exists(sharedPath("storage/services/data/com.google.android.gms/files/checkin_id_token"))) return;
    if (setting("megler.push") == "on") queue("push", "on");
    else if (setting("megler.push").isEmpty()) {
        bb::system::SystemDialog *d = new bb::system::SystemDialog(t("bb10.push.yes"), t("bb10.push.no"), this);
        d->setTitle(t("bb10.push"));
        d->setBody(t("bb10.push.ask"));
        d->setProperty("megler.shown", QDateTime::currentMSecsSinceEpoch());
        connect(d, SIGNAL(finished(bb::system::SystemUiResult::Type)), this, SLOT(onPushAnswered(bb::system::SystemUiResult::Type)));
        d->show();
    }
}

void Library::onPushAnswered(bb::system::SystemUiResult::Type result)
{
    bb::system::SystemDialog *d = qobject_cast<bb::system::SystemDialog *>(sender());
    if (!d) return;
    const qint64 after = QDateTime::currentMSecsSinceEpoch() - d->property("megler.shown").toLongLong();
    log(QString("library: the notifications of closed apps: the question answered %1 after %2 ms").arg((int)result).arg(after));
    d->deleteLater();
    /* (An answer within the first second is no one's; anything but the two buttons is none, and it is asked again another time.) */
    if (after < 1000) return;
    if (result == bb::system::SystemUiResult::ConfirmButtonSelection) setPush(true);
    else if (result == bb::system::SystemUiResult::CancelButtonSelection) setSetting("megler.push", "off");
}

void Library::setPush(bool on)
{
    setSetting("megler.push", on ? "on" : "off");
    log(QString("library: the notifications of closed apps are switched %1").arg(on ? "on" : "off"));
    queue("push", on ? "on" : "off");
}

/* It is on the phone: it runs, or its part without a window is asked for; and where that does not come up either, the app itself, as which BlackBerry 10 asks for its permissions. */
void Library::pushBegin()
{
    if (pushRuns()) return;
    pushInvoke();
    QTimer::singleShot(4000, this, SLOT(pushAsked()));
}

/* Its part without a window started, or, as it runs, told to look at Megler's settings again. */
void Library::pushInvoke()
{
    bb::system::InvokeRequest req;
    req.setTarget("megler.push.headless");
    req.setAction("bb.action.OPEN");
    req.setMimeType("application/x-megler-push");
    bb::system::InvokeTargetReply *reply = m_invoke->invoke(req);
    if (reply) {
        reply->setParent(this);
        connect(reply, SIGNAL(finished()), reply, SLOT(deleteLater()));
    }
}

/* Chats in the Hub (app/bb10-push/hub.c): each app with a place of its own there, or its chats among the phone's notifications. */
void Library::setHub(bool on)
{
    setSetting("megler.hub", on ? "" : "off");
    log(QString("library: the apps' chats have a place of their own in the Hub: %1").arg(on ? "on" : "off"));
    if (pushRuns()) pushInvoke();
}

void Library::pushAsked()
{
    if (pushRuns() || setting("megler.push") != "on") return;
    log("library: Megler Notifications does not run: it is opened, for BlackBerry 10 to ask for its permissions");
    queue("push-open", "-");
}

/* What the settings' page says of it. */
QString Library::pushState() const
{
    if (setting("megler.push") != "on") return QString();
    QFile f(sharedPath("push/state.txt"));
    QString word = pushRuns() && f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readLine()).trimmed() : QString("none");
    if (word != "connected" && word != "offline" && word != "no-account" && word != "refused" && word != "waits") word = "none";
    return t("bb10.push.state." + word);
}
