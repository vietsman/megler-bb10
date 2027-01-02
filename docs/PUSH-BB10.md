# Notifications of closed apps on BlackBerry 10

Android apps get their messages by Google Play services: one connection to `mtalk.google.com` for the whole phone, over which Google sends each message with the name of the app it is for
(Firebase Cloud Messaging). Google Play services start that app, whether it ran or not, and the app shows its notification.

In Megler Google Play services live in the process of each app that uses them. So the connection was made by an app that ran, and:

- with no app running there was none, and no message came;
- of two apps that ran each ended the other's connection, as Google keeps one for a phone;
- a message for an app that did not run came to one that did, which had nobody to give it to
  (`W/GCM: broadcast intent callback: result=CANCELLED forIntent { act=com.google.android.c2dm.intent.RECEIVE … }` in users' logs, several a minute), and was lost.

## Megler Notifications

`app/bb10-push/push.c`, `megler-push`: an app of BlackBerry 10's of its own that has no window (`Invoke-Target-Type: application.headless`, `_sys_run_headless`, `_sys_headless_nostop`). The phone
starts it as it is switched on (`bb.action.system.STARTED`) and lets it be. Such a part of an app is given 3 MB of memory (`RLIMIT_DATA`; 30 with the largest class there is); it uses 0.4.

**It is ended all the same where the phone is short of memory**: the navigator then ends the programs that were opened the longest ago (its MemoryMonitor's LRU queue), and one without a window is never opened. On a Leap it was gone ten minutes after its start, as Kodi and TikTok had been there, and no message came to a closed app. So it has a timer of the phone's that starts it every ten minutes (`timer_set`; `bb.action.system.TIMER_FIRED`; since 10.3; one of five minutes is refused, and so is one of a name that is there), and an app of Megler's that runs asks for it within a minute (`pushed.c`). Tried and of no use: a process that root starts for it, in a group and a session of its own or not. The launcher ends all that a program has started, whoever it belongs to; what an SSH session starts lives on.

1. It signs in to `mtalk.google.com` (5228, 443, 5229, 5230) with the number that Google gave this phone: Google Play services write it to `files/checkin_id_token` in their data. The protocol is
   MCS, which Chromium has in the open (`google_apis/gcm`): a tag, a length, a protobuf. TLS is BearSSL's (`fetch.c`).
2. A message is written to `storage/services/data/push/<package>/`, a file each, a line for each value.
3. If the app runs, it finds it there within half a second (`app/bb10/pushed.c`). Whether it runs is told by the lock each player holds as long as it has its app's data: `push/running/<package>` in the shared folder (`player.lock` in the app's own says the same to the app's other processes: a folder of its own group's alone).
4. If it does not, root starts it as the launcher would, under its own name (its group is what BlackBerry 10 knows an app by: the Hub has its notices as its own), with `--push`: no window, one priority
   lower than the app in front, 30 MB being far too little for an Android app that was started without root. One after the other, a minute at the most for each before the next.
   The launcher gives an app's folder its links (`app`, `config`, `db`, `shared`, `pps`) as it starts the app, in the path space and not on the disk: after a restart of the phone an app that nobody has opened has none. The start script makes them (`ln -sP`), and names the player by its real path. Seen on a Leap after its restart: megler-push was there by itself, and no app was started.
5. The framework (`megler.Push`) gives the messages to the app's receivers as Google Play services would, `com.google.android.c2dm.intent.RECEIVE` in order. The app is told that nobody sees it
   (`IMPORTANCE_CACHED`), so that Firebase shows its notification by itself. Google Play services' work of a phone's start is not done in such a process.
6. It ends when it has nothing to do: 45 s after its last message, two minutes where a service it started runs, four where one is in the foreground. If its user opens it meanwhile, that process ends
   first: two of one app would write the same files.

As long as `megler-push` runs (it holds `push/push.lock`), Google Play services in an app hear that there is no such name as `mtalk.google.com` (`megler_set_push_elsewhere`): their connection would end its.

What it does is in `push/push.log`: for which app a message was, how large, whether the app ran. What a message says is nowhere but in its file, until the app has it.

**What lies between may end a connection that says nothing** (0.1.0.94). On the Leap, with a VPN on, 189 of 198 connections of 2026-12-31 were closed after 40 to 56 s of silence, as we spoke after 300 s and more; each was signed in to again, 233 times in a day.
From 19:07 on Google refused the sign-in (error 401) at every try, and took it at once with the same number from the program started anew at 00:33. That so many sign-ins are why is likely and not proven. Now two ends in a row after about the same silence are taken for
such a limit, and on this network something is said after three quarters of it, no more often than each 30 s (`closed_after`). Another network begins with 300 s again. The limit is kept in `push/limit.txt` for six hours, with the network it is of
(0.1.0.95): the navigator had ended the program 31 times in the night after, and each start learnt it anew by two connections lost, 99 sign-ins in nine hours. Each refusal is in `push.log`.

## What the user sees

The library asks once whether closed apps may notify (Megler's setting *Notifications of Closed Apps*), installs the program (90 KB, `megler-push.bar` in Megler's package) and opens it once, for BlackBerry 10
to ask for its two permissions. An app's own setting has it wait instead (*Notifications While Closed*); one that rests in the background waits too, and Google Play does unless it is said otherwise.

If the phone's installer refuses the program, Megler is as it was.

## Chats in the Hub

BlackBerry 10's own messengers have a place of their own in the Hub. It is an account that a program gives it by `libunifieddatasourcec` (`_sys_access_pim_unified`), with an entry for each chat.
`megler-push` does so for all of Megler's apps (`hub.c`), being the one that is always there:

- a notification of a conversation (Android's `MessagingStyle`: WhatsApp, Telegram, Messenger and others) is written down by the app's player, `push/hub/<package>/<key>`, instead of being given to the
  phone's notifications, and a byte in `push/hub.fifo` says so;
- what each chat last said is kept in the program's own folder, for the Hub is told all of an entry each time; in the shared one, which other programs may read, it is for the moment until it is told;
- the app's account is made at its first chat, with the app's name and icon. A chat is one entry, which says its last message; it stays when the app takes its notification away, and is read then;
- pressed, the Hub asks for whoever shows an entry of its type, which is `megler-push`: it has the launcher open the app, and its player finds in `push/pressed/<package>` which chat it is for.

*Chats in the Hub* in Megler's settings turns it off: the places go, and chats are among the phone's notifications. So they are where the Hub refuses.

`tools/test-hub.c`: both sides with a stand-in for the Hub, 42 checks.

## What it does not do

- Apps that have a connection of their own and no Firebase (Telegram without Google Play services, say) hear of nothing while they are closed.
- microG has a number of its own for the phone: an app set to microG has its messages as before, while it runs.
- Messages for Google Play services themselves are dropped.

## Tests

- `tools/test-push.c`: the program with stand-ins for Google's server, the phone's folders and root, and 3,000 damaged messages: 132 checks.
- `core/tests/app/push`, `mg_java_tests.c` `run_push`: an app started for three messages that wait, and one that is given a message as it runs.

## Root is given up by an app that is started for its message (2026-12-31)

A program that root has made another user's (`__root`, then `on -u 100:...`, as start_script does) may be root again when it asks: `seteuid(0)` and `setuid(0)` succeed, on the Leap (`probe/rootagain.c`; found by
the author of TriShot's session). From a root session without `__root` they do not. The player gives the ability up for good, with all it starts, before any of the app's code runs (`player.c`, root_given_up),
and does not run the app where `seteuid(0)` still succeeds. megler.test.notices started that way runs as before. (On a phone with `__root` in /base/bin every program can ask that for root: this closes our own way, not
that one.) Not known: whether a phone without use.berrycore lets root start a program out of /apps at all (PathTrust); `error: on said` in push.log would say that it does not.
