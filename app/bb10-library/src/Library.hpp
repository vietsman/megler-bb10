/*
 * Megler on BlackBerry 10: the library app's model -- the apps in Megler's library, what is being done to them, Megler's
 * settings and the texts of its screens -- for the QML screens (assets/*.qml), as the W10M shell's Library and Settings
 * are for its screens there (megler-w10m app/Megler/library, shell/Settings).
 *
 * Every change to the library is a step of megler-lib.sh (beside the app), run one at a time in a QProcess: the core's
 * work on an APK and the installer's on a BAR are the player's tools (app/bb10/tool.c), and a step can take a minute.
 */
#ifndef MEGLER_BB10_LIBRARY_HPP
#define MEGLER_BB10_LIBRARY_HPP

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPair>
#include <QProcess>
#include <QMap>
#include <QStringList>
#include <QTimer>
#include <QVariant>
#include <bb/system/SystemUiResult>

namespace bb { namespace system { class InvokeManager; class InvokeRequest; class CardDoneMessage; } }
class QNetworkAccessManager;
class QNetworkReply;

class Library : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList apps READ apps NOTIFY appsChanged)
    Q_PROPERTY(int appsRevision READ appsRevision NOTIFY appsChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QString busyApp READ busyApp NOTIFY statusChanged)
    Q_PROPERTY(bool otaRuns READ otaRuns NOTIFY statusChanged)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString otaState READ otaState NOTIFY otaChanged)
    Q_PROPERTY(int outdated READ outdated NOTIFY appsChanged)

public:
    explicit Library(QObject *parent = 0);

    /* The library's apps, and Android's Settings where they are not among them (reload). */
    QVariantList apps() const { return m_shown; }
    int appsRevision() const { return m_appsRevision; }     /* another number whenever anything of them is other */
    /* What the library is doing; and while it does nothing else, whose code is being compiled (Compile.cpp). */
    QString status() const { return !m_status.isEmpty() ? m_status : otaRuns() ? m_otaState : compileStatus(); }
    bool busy() const { return m_proc != 0 || otaRuns(); }
    /* The app the status is about: the one whose step runs, or whose code compiles; empty when it is about none, several, or Megler itself. */
    QString busyApp() const;
    /* A newer Megler is being downloaded. */
    bool otaRuns() const { return m_otaProc != 0 && m_otaTimer != 0 && m_otaTimer->isActive(); }
    QString version() const;
    void tellVersion();

    /* Texts: the W10M shell's (strings/<language>.json) with BB10's own over them (strings/bb10.<language>.json). */
    Q_INVOKABLE QString t(const QString &key) const;
    Q_INVOKABLE QString tf(const QString &key, const QVariantMap &args) const;
    Q_INVOKABLE QString tn(const QString &key, int n, const QVariantMap &args) const;
    Q_INVOKABLE QString languageName() const { return m_language; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void addFile(const QString &path);
    Q_INVOKABLE void installHome(const QString &package);
    /* An app that Megler brings and the library has not (`brought` in the list): taken in and put on the home screen. */
    Q_INVOKABLE void installBrought(const QString &package);
    Q_INVOKABLE void open(const QString &package);
    Q_INVOKABLE void uninstall(const QString &package);
    Q_INVOKABLE void remove(const QString &package);
    /* An app taken out of the library: its data in Megler's storage goes now, not at a next start it will not have
     * (megler-lib.sh's step clear-data-now). */
    Q_INVOKABLE void clearDataNow(const QString &package);
    Q_INVOKABLE void clearData(const QString &package);
    Q_INVOKABLE void clearCache(const QString &package);
    Q_INVOKABLE void checkRoot();
    Q_INVOKABLE void saveLogs();
    /* Settings' Probe (megler-lib.sh probe: logs/megler-probe.log, shown as the log of "megler-probe"). */
    Q_INVOKABLE void probe();
    /* An app's data from a ZIP ("data": its OBB and Android/data), a ZIP into /sdcard/<folder> ("sdcard"), or what that
     * put there taken away ("remove"); megler-lib.sh's steps data-zip, sdcard-zip, sdcard-remove. */
    Q_INVOKABLE void dataZip(const QString &package, const QString &zip, const QString &mode, const QString &folder);
    Q_INVOKABLE QVariantMap app(const QString &package) const;
    Q_INVOKABLE QStringList downloads() const;

    /* Settings (settings.ini): Megler's (megler.<name>) and an app's own (app.<package>.<name>, empty = as in Megler). */
    Q_INVOKABLE QString setting(const QString &key) const;
    Q_INVOKABLE void setSetting(const QString &key, const QString &value);
    Q_INVOKABLE QString phoneLocale() const;
    Q_INVOKABLE QString logText() const;
    Q_INVOKABLE QString appLogText(const QString &package) const;
    Q_INVOKABLE void openUrl(const QString &url);

    /* Google Play (the W10M shell's ui/GooglePlay): the question at the first start, where Megler has Google's APKs. */
    Q_INVOKABLE bool googlePlayBundled() const;
    Q_INVOKABLE void answerGooglePlay(bool wanted);
    Q_INVOKABLE void chooseGoogleServices(const QString &chosen, const QString &before);
    Q_INVOKABLE bool googleServicesInstalled() const;
    Q_INVOKABLE bool mgcagentAvailable() const;
    /* Whether the phone has keys of its own (a Passport, a Classic, a Q10, a Q5). */
    Q_INVOKABLE bool phoneHasKeys() const;

    /* An app's permissions (the W10M shell's PermissionsScreen): the groups its manifest asks for, and what is kept. */
    Q_INVOKABLE QVariantList permissionsOf(const QString &package) const;
    Q_INVOKABLE void setPermission(const QString &package, const QString &group, const QString &state);

    /* The phone's folders an app sees in /sdcard (player/folders.c): all of them by default. */
    Q_INVOKABLE QVariantList folders(const QString &package) const;
    Q_INVOKABLE void setFolder(const QString &package, const QString &name, bool on);

    /* Megler's updates (the W10M shell's ui/Ota): GitHub's releases asked, a newer BB10 BAR downloaded, checked, installed. */
    QString otaState() const { return m_otaState; }
    Q_INVOKABLE void checkOta();
    Q_INVOKABLE void downloadOta();
    Q_INVOKABLE void stopOta();
    /* The apps whose BAR an older Megler made (Update All), and making them again. */
    int outdated() const;
    Q_INVOKABLE void updateAll();

    /* The default apps (Defaults.cpp: defaults.ini of the apps folder, megler.Resolver): the browsers the library's apps
     * have, a key's value ("" none) and setting it ("" takes it out), the sites an app's links name, the "Always" answers
     * (of one app, or of all with ""), and forgetting an app's. */
    Q_INVOKABLE QVariantList browsers() const;
    Q_INVOKABLE QString defaultOf(const QString &key) const;
    Q_INVOKABLE void setDefault(const QString &key, const QString &value);
    Q_INVOKABLE QVariantList linkDomains(const QString &package) const;
    Q_INVOKABLE QVariantList alwaysAnswers(const QString &package) const;
    Q_INVOKABLE int clearAlways(const QString &package);
    QString kindInWords(const QString &kind) const;

    /* In the Background ("run" or "rest", megler.background and app.<package>.background): set, and the apps on the home
     * screen whose BAR was made the other way made again (a resting app's BAR asks no run_when_backgrounded). */
    Q_INVOKABLE void setBackground(const QString &package, const QString &value);
    /* The notifications of closed apps: ClosedApps.cpp. */
    Q_INVOKABLE void setPush(bool on);
    Q_INVOKABLE QString pushState() const;
    Q_INVOKABLE void setHub(bool on);
    /* The phone's text messages and calls for an app (app.<package>.phone, "on" or nothing): whether its APK asks Android for any; and given or not, its BAR made again. */
    Q_INVOKABLE bool phoneWanted(const QString &package) const;
    Q_INVOKABLE void setPhone(const QString &package, bool on);
    /* What the app's files take, as its own app measured them (storage/apps/<package>/storage.txt): app (its APK and compiled code),
     * data, cache, total (in words, "12.3 MB") and at (when); at empty where it never did. */
    Q_INVOKABLE QVariantMap storageSizes(const QString &package) const;
    Q_INVOKABLE QString inWords(double bytes) const;
    /* Free Up Space (FreeSpace.cpp): what can go, asked and answered with freeSpaceFound; the chosen things removed, with
     * freeSpaceAt for each app whose cache is being cleared and freeSpaceDone at the end. */
    Q_INVOKABLE void freeSpaceLook();
    Q_INVOKABLE void freeSpaceRemove(const QStringList &keys);
    /* After a Megler Update (megler.afterUpdate: "all", "listed", "" for listed where the list is there): the testers'
     * list's path, and its state for Settings ("" there, "none" not there, "empty" naming no app). */
    Q_INVOKABLE QString afterUpdateList() const;
    Q_INVOKABLE QString afterUpdateListState() const;

signals:
    void appsChanged();
    void statusChanged();
    /* A step ended: what ("import", "home", ...), for which package, whether it worked, and what it said. */
    void finished(const QString &what, const QString &package, bool ok, const QString &message);
    void rootChecked(bool ok, const QString &text);
    void askGooglePlay();
    void otaChanged();
    /* A newer Megler is on GitHub: its version, its BAR's size in MB, its release's notes. */
    void otaOffer(const QString &version, const QString &size, const QString &notes);
    /* The page Free Up Space: to be opened (Android's Settings asked), what was found, how the removal goes, how it ended. */
    void askFreeSpace();
    void askPermissions(const QString &package);
    void freeSpaceFound(const QVariantList &things, int unmeasured, bool listed);
    void freeSpaceAt(const QString &package);
    void freeSpaceDone(const QString &freed, int failed, const QString &later);
    /* An app's cache, cleared now or (`done` false) at its next start. */
    void cacheCleared(const QString &package, bool done);

private slots:
    void onOutput();
    void onFinished(int code, QProcess::ExitStatus status);
    void onInvoked();
    void onInvokedWith(const bb::system::InvokeRequest &request);
    void onUninstallAnswered(bb::system::SystemUiResult::Type result);
    void onPushAnswered(bb::system::SystemUiResult::Type result);
    void pushAsked();
    void onReleases(int code, QProcess::ExitStatus status);
    void onOtaSays();
    void onOtaProgress();
    void onOtaDownloaded(int code, QProcess::ExitStatus status);
    void onFreeLooked();
    void onFreeRemoved();
    void onSettleAsked();
    void onSettleLate();
    void onChildCardDone(const bb::system::CardDoneMessage &message);
    void compileNext();
    void onRestart();
    void compileAgain();
    void compileLeave();
    void onFront();
    void onBehind();
    void handedOver();
    void onCompileOutput();
    void onCompiled(int code, QProcess::ExitStatus status);

private:
    struct Step {
        QString what, arg;
    };
    void queue(const QString &what, const QString &arg);
    void next();
    void reload();
    void log(const QString &line) const;
    void loadStrings();
    void askUninstall(const QString &package, const QString &by);
    QString stepText(const QString &line) const;

    QVariantList m_apps, m_shown;                    /* what is in the library; and that with what Megler brings and is not */
    QVariantMap described(const QString &package);
    QStringList m_broughtWanted;                     /* apps of Megler's own on their way to the home screen (installBrought) */
    int m_appsRevision;
    QHash<QString, QPair<QString, QVariantMap> > m_described;      /* what each APK was read to be, and of which file that is */
    QString m_status, m_language, m_out, m_error, m_lastDone;
    QList<Step> m_queue;
    Step m_current;
    QProcess *m_proc;
    QVariantMap m_strings, m_english;
    QStringList m_launchAfterHome, m_openAfterInbox;
    /* Apps found gone from the home screen as they were opened, and put there again: once each while the library runs. */
    QStringList m_homeAgain;
    /* Apps an app handed over to install (from-apps/), on their way to the home screen: package -> the name it gave. */
    QMap<QString, QString> m_appInstalls;
    bool m_homeAll, m_updateAll, m_otaAtStart;
    QNetworkAccessManager *m_net;
    QProcess *m_otaProc;
    class QTimer *m_otaTimer;
    void otaFailed(const QString &why);
    QString m_putFrom;                               /* an update's files that are to be put in place */
    QString m_restarts;                              /* the app that is to be opened again once it has ended */
    int m_restartsTurns;
    class QTimer *m_restartTimer;
    bool takes(const QString &path) const;
    bool putInPlaceLeft();
    void putInPlace();
    void readForm();
    QString m_form;                                  /* of the library that runs, as its package says it (library.form) */
    bool m_otaNotInPlace;                            /* its files could not be put in this one's place: the package, the next time */
    QString m_otaState, m_otaUrl, m_otaVersion, m_otaDigest, m_otaFile;
    bool m_otaStopped;
    qint64 m_otaSize;
    /* Its download in part (app/bb10/update.h): what the player said, how much has come of how much, and how much of the new package is put together (-1: none of it). */
    QByteArray m_otaRead;
    QStringList m_otaSaid, m_otaRoom;
    qint64 m_otaCame, m_otaToCome;
    int m_otaPut;
    void googlePlayTick();
    void keepAwake(bool on);
    void nothingOfOurs();
    void readFlags();
    /* Update All by itself at the first start of a new Megler (LibraryMore.cpp), and whether one is under way. */
    void afterUpdateStart();
    void afterUpdateSame(const QString &said);
    bool m_afterUpdate, m_afterUpdateOff;            /* it runs; it was put off, the battery being low */
    QStringList m_afterUpdateApps;                   /* those that the step home-same looks at */
    bb::system::InvokeManager *m_invoke;
    /* An app's cache cleared by its own BAR, and Free Up Space's removal under way (FreeSpace.cpp). */
    void settle(const QString &package);
    void settled();
    void cacheEnded(const QString &package, bool done);
    void freeNext();
    void forgetSettings(const QString &package);
    qint64 cacheOf(const QString &package, bool *measured) const;
    QString m_settling;
    class QTimer *m_settleTimer;
    QStringList m_freeCaches, m_freeLater, m_freeChosen;
    qint64 m_settleHad, m_freed;
    int m_freeFailed;
    bool m_freeing;
    /* The apps' code compiled ahead of time (Compile.cpp): those that wait, those under way, two at the most, those left for a while. */
    void compileMissing();
    void installedFor(const QString &package);
    QString compileStatus() const;
    QString codeOf(const QString &package) const;
    enum { COMPILES = 2 };
    struct Compile {
        QProcess *process;                           /* 0: none under way */
        QString package, folder;
        int percent;
        bool light;                                  /* its first code alone (lightFirst) */
        qint64 needs;                                /* of the phone's memory, at the most */
        QElapsedTimer since;
    } m_compiles[COMPILES];
    int compilesNow() const;
    int compileOf(const QObject *process) const;
    bool compiling(const QString &package) const;
    bool roomForAnother(const QString &package) const;
    bool inPlace(const QString &package) const;
    int failed(const QString &package, bool once) const;
    bool lightFirst(const QString &package) const;
    void clearCompiled() const;
    void readCompile(int which);
    QStringList m_toCompile, m_notCompiled;
    bool m_compileReady;
    bool m_pushLooked;
    void pushLook();
    void pushBegin();
    void pushInvoke();
    class QTimer *m_compileTimer;
    /* While an app is in front of its user nothing is compiled, but for the app that this one asked to have installed: which app each was asked for by. */
    class QTimer *m_compileWait;
    QString m_compileWaitsFor;
    bool m_compileRests;                             /* till the phone has cooled */
    bool m_front;                                    /* the library itself is on the screen (once it came back to it): then no app is */
    QElapsedTimer m_frontFor;                        /* since it came there, or was started */
    QMap<QString, QString> m_askedBy;
};

#endif
