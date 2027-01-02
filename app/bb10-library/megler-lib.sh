#!/bin/sh
# Megler's library on BlackBerry 10: the steps of what the library app (src/Library.cpp) is asked to do, one at a time.
#
#   megler-lib.sh <what> [<package or file>]
#
# Each line it prints is one of
#   step: <text>        what it is doing now (the library shows it)
#   done: <what> <pkg>  it is done
#   error: <text>       it is not
# and anything else is for the log. The heavy parts are the player's tools (megler-player --tool, app/bb10/tool.c): the
# core reads an APK and unpacks a bundle, makes a BAR, and installs it as root.
#
# Megler's shared folder (the access_shared permission's) holds the library: apks/<package>.apk (and .apk.splits),
# library/<package>.json (the APK's report) and .png (its icon), .home when its own app is on the home screen;
# inbox/ (APKs put there over USB or by the test kit, taken in at the library's start); android/ (the Android root);
# storage/ (the apps' shared storage); aot/ (the apps' code compiled ahead of time, src/Compile.cpp); logs/; settings.ini.
#
#   MEGLER_PLAYER   the player (the library's own copy, app/native/megler-player)
#   MEGLER_DPI      the density a bundle's splits are chosen for; MEGLER_LANGS its languages ("ru,en")
M=/accounts/1000/shared/misc/megler
P=${MEGLER_PLAYER:-app/native/megler-player}
APKS=$M/apks
LIB=$M/library
INBOX=$M/inbox
BARS=$M/bars
STORAGE=$M/storage
LOGS=$M/logs
mkdir -p $APKS $LIB $INBOX $BARS $STORAGE $LOGS
# (Megler's own folders are none of the phone's pictures and music: its media library went through every file an app wrote there, the app's own work on the
# flash waiting for it. The apps' shared storage is, but for what is there for Megler's services and the apps' own Android folder.)
# (The Android root is root's and the library's user cannot write in it: a folder it cannot write in is left to the step that owns it, not a reason for the
# shell to end the step -- the shell ends on a failed redirection of ":" (the 2026-12-30 start after an update with the android folder root's).)
for d in android aot apks apps bars bundled inbox library logs services splash storage/services storage/sdcard/Android; do
  [ -d $M/$d ] && [ -w $M/$d ] && [ ! -f $M/$d/.nomedia ] && ( : > $M/$d/.nomedia ) 2>/dev/null || true
done

json_get() { sed -n "s/.*\"$1\":\"\([^\"]*\)\".*/\1/p" "$2" | sed -n 1p; }
# (A non-digit after the number: QNX's sed gave the group one digit and the rest to the ".*" after it -- Play Store's 8.)
json_num() { sed -n "s/.*\"$1\":\([0-9][0-9]*\)[^0-9].*/\1/p" "$2" | sed -n 1p; }
fail() { echo "error: $*"; exit 1; }

# The phone's apps as the Java apps see them (megler_run_config.apps_dir; the player's --apps, apps/ by default): apps.txt,
# a line for each app on the home screen -- package, launcher activity, label, version name, version code, by tabs -- and
# its icon as <package>.png. An app store's install is done when its app is here at the APK's version (megler.Installs).
# And <package>/: its activities and the services other apps may bind (activities.json, services.json: megler.PhoneApps --
# another app's activity started, the Play Store's licensing service bound), written again when the APK is another
# (source.txt: its path, size and version), as the W10M library's PhoneAppsList does. The player's tool does it, in a second for 25
# apps: this script took 9 to 45, some twenty programs started for each.
APPS=$M/apps
apps_list() { "$P" --tool apps $M; }

# Android's Settings where they are not in the library: the library's list has them all the same, as an app that is not installed (Library.cpp, reload), by the name, the version and the
# picture this reads of the APK in the package. Once for each Megler ($1), or where they are missing.
brought_told() {
  s=app/native/platform-apps/AndroidSettings.apk
  [ -f $s ] && [ ! -f $APKS/com.android.settings.apk ] || return
  [ -z "$1" ] && [ -s $LIB/com.android.settings.json ] && [ -s $LIB/com.android.settings.png ] && return
  "$P" --tool report $s > $LIB/com.android.settings.json.new && mv -f $LIB/com.android.settings.json.new $LIB/com.android.settings.json
  "$P" --tool icon $s $LIB/com.android.settings.png
}

# A file into the import's folder: one that an app handed over (from-apps/) is Megler's already and is moved, which costs
# nothing on the same volume; one that Megler brings (its package's google/, or bundled/) gets a second name there, which
# costs nothing either, where a copy of Google Play services is 260 MB; any other is copied.
take() {
  case $1 in
    $M/from-apps/*) mv "$1" "$2" 2>/dev/null || cp "$1" "$2" ;;
    $M/bundled/*|*app/native/google/*|*app/native/platform-apps/*) named "$1" "$2" || { cp "$1" "$2" && chmod a+r "$2" 2>/dev/null; [ -s "$2" ]; } ;;
    *) cp "$1" "$2" ;;
  esac
}

# A second name for a file, where every app may read it by that: an app reads the APKs as itself, and a package's own files
# are for its own app alone as BlackBerry 10's installer leaves them (0660, seen on the Leap 2026-12-28): root lets others read this one.
readable() { case $(ls -l "$1" 2>/dev/null) in -??????r*) return 0 ;; esac; return 1; }
named() {
  ln "$1" "$2" 2>/dev/null || return 1
  readable "$2" && return 0
  "$P" --tool root "chmod 664 '$2'" > /dev/null 2>&1
  readable "$2" && return 0
  rm -f "$2"
  return 1
}

# What this package brings too is not kept twice: the library's copy ($2) is the package's file ($1) by a second name, where the two have the same bytes. Google's APKs
# and Settings' are 420 MB, and an update of Megler brings them anew. The file keeps the time that the copy had: by that and its size an app's compiled code is known.
once() {
  [ -f "$1" ] && [ -f "$2" ] || return
  "$P" --tool same "$1" "$2" || return
  "$P" --tool root "touch -r '$2' '$1'; chmod 664 '$1'" > /dev/null 2>&1
  rm -f "$2.new"
  named "$1" "$2.new" && mv "$2.new" "$2" && echo "kept once: ${2##*/}"
}

# Every app has this Megler's player from the moment the root it goes with is in place (tool.c, players-put); once for each Megler. Update All goes through the apps after that, one by one.
players() {
  mkdir -p $M/bin
  [ "$(cat $M/bin/players.txt 2>/dev/null)" = "$(cat app/native/version.txt)" ] && return
  "$P" --tool players-put "$P" && cat app/native/version.txt > $M/bin/players.txt
}

# What the BAR of the app $pkg is made of: its name, version and icon, and what its settings here ask of BlackBerry 10.
home_of() {
  [ -s $LIB/$pkg.json ] || describe $pkg
  label=$(json_get label $LIB/$pkg.json)
  [ -n "$label" ] || label=$pkg
  ver=$(json_get versionName $LIB/$pkg.json)
  [ -n "$ver" ] || ver=1
  icon=$LIB/$pkg.png
  [ -f $icon ] || icon=app/native/assets/images/megler.png
  # (In the Background: the app's own setting, else Megler's; "rest" makes a BAR that asks no run_when_backgrounded.)
  bg=$(sed -n "s/^app\.$pkg\.background=//p" $M/settings.ini 2>/dev/null | sed -n 1p)
  [ -n "$bg" ] || bg=$(sed -n "s/^megler\.background=//p" $M/settings.ini 2>/dev/null | sed -n 1p)
  rests=
  [ "$bg" = rest ] && rests=--rests
  # (A game's first activity asks to be held on its side: BlackBerry 10 starts the app so.)
  sideways=
  [ "$(json_get orientation $LIB/$pkg.json)" = landscape ] && sideways=--sideways
  # (The phone's text messages and calls, for an app the user has given them to in its settings here: BlackBerry 10 asks once more at its next start. app/bb10/phonewatch.c.)
  asks=
  if [ "$(sed -n "s/^app\.$pkg\.phone=//p" $M/settings.ini 2>/dev/null | sed -n 1p)" = on ]; then
    grep -q -E '"android\.permission\.(RECEIVE|READ)_SMS"|"smsRetriever":true' $LIB/$pkg.json && asks=access_sms_mms
    grep -q '"android\.permission\.READ_CALL_LOG"' $LIB/$pkg.json && asks=$asks${asks:+,}access_phone,read_phonecall_details
    [ -n "$asks" ] && asks="--asks $asks"
  fi
}

# That BAR made as the file $1; with - its form alone is said (tool.c, bar).
home_bar() {
  set -- "$1" megler.$pkg "$label" "$ver" $icon "$P" $rests $sideways $asks $APKS/$pkg.apk
  if [ -d $APKS/$pkg.apk.splits ]; then set -- "$@" --splits $APKS/$pkg.apk.splits; fi
  "$P" --tool bar "$@" --data-home --storage $STORAGE --root $M/android
}

# An APK or a bundle (.apks .xapk .apkm) taken into the library; its package said at the end.
import_file() {
  f=$1
  name=${f##*/}
  ext=${name##*.}
  tmp=$M/.import
  rm -rf $tmp
  mkdir -p $tmp
  case $ext in
    apk|APK)
      if [ -d "$f" ]; then
        # A folder of one app's APKs, its base and its splits: what an app's PackageInstaller session committed (an app
        # store's install, handed over by the player's install_apk). The base is the one whose manifest names no split.
        echo "step: copy $name"
        mkdir -p $tmp/x.apk.splits
        for a in "$f"/*.apk "$f"/*.APK; do
          [ -f "$a" ] || continue
          "$P" --tool report "$a" > $tmp/one.json 2>/dev/null
          if grep -q 'its split' $tmp/one.json; then take "$a" $tmp/x.apk.splits/ || fail "copy $name"
          elif [ ! -f $tmp/x.apk ]; then take "$a" $tmp/x.apk || fail "copy $name"
          else fail "two bases in $name"; fi
        done
        [ -f $tmp/x.apk ] || fail "no base APK in $name"
        ls $tmp/x.apk.splits/*.apk > /dev/null 2>&1 || rm -rf $tmp/x.apk.splits
      else
        echo "step: copy $name"
        take "$f" $tmp/x.apk || fail "copy $name"
      fi
      ;;
    apks|APKS|xapk|XAPK|apkm|APKM|zip|ZIP)
      echo "step: unpack $name"
      "$P" --tool unpack "$f" $tmp/x.apk $tmp/x.apk.splits ${MEGLER_DPI:-320} "${MEGLER_LANGS:-en}" > $tmp/unpack.txt 2>&1
      cat $tmp/unpack.txt
      [ -f $tmp/x.apk ] || fail "unpack $name"
      ;;
    *) fail "not an APK: $name" ;;
  esac
  echo "step: read $name"
  if [ -d $tmp/x.apk.splits ]; then "$P" --tool report $tmp/x.apk $tmp/x.apk.splits > $tmp/report.json
  else "$P" --tool report $tmp/x.apk > $tmp/report.json; fi
  pkg=$(json_get package $tmp/report.json)
  [ -n "$pkg" ] || { cat $tmp/report.json; fail "unreadable $name"; }
  rm -rf $APKS/$pkg.apk $APKS/$pkg.apk.splits
  mv $tmp/x.apk $APKS/$pkg.apk || fail "keep $name"
  [ -d $tmp/x.apk.splits ] && mv $tmp/x.apk.splits $APKS/$pkg.apk.splits
  cp $tmp/report.json $LIB/$pkg.json
  if [ -d $APKS/$pkg.apk.splits ]; then "$P" --tool icon $APKS/$pkg.apk $LIB/$pkg.png $APKS/$pkg.apk.splits
  else "$P" --tool icon $APKS/$pkg.apk $LIB/$pkg.png; fi
  rm -rf $tmp
  echo "done: import $pkg"
}

# The report and icon of an APK in apks/ that has none yet (put there by tools/bb10-install-apk.sh, or kept from before).
describe() {
  pkg=$1
  [ -f $APKS/$pkg.apk ] || return
  if [ -d $APKS/$pkg.apk.splits ]; then "$P" --tool report $APKS/$pkg.apk $APKS/$pkg.apk.splits > $LIB/$pkg.json
  else "$P" --tool report $APKS/$pkg.apk > $LIB/$pkg.json; fi
  "$P" --tool icon $APKS/$pkg.apk $LIB/$pkg.png > /dev/null
}

op=$1
shift
case $op in
  import)
    import_file "$1"
    ;;
  inbox)
    # Every APK and bundle in inbox/, taken in and taken away from there.
    for f in $INBOX/*; do
      [ -f "$f" ] || continue
      ( import_file "$f" ) && rm -f "$f"
    done
    for a in $APKS/*.apk; do
      [ -f "$a" ] || continue
      pkg=${a##*/}
      pkg=${pkg%.apk}
      [ -s $LIB/$pkg.json ] || { echo "step: read $pkg"; describe $pkg; }
    done
    apps_list
    echo "done: inbox -"
    ;;
  home)
    # The app's own BAR, made here and installed: its icon on the home screen.
    pkg=$1
    [ -f $APKS/$pkg.apk ] || fail "no APK of $pkg"
    home_of
    # (An app that is there from a package of the same form but for Megler's own player gets that alone: tool.c, player-put.)
    form=$(home_bar - | sed -n 's/^form: //p')
    if [ -n "$form" ] && [ -f $LIB/$pkg.home ] && [ "$(cat $LIB/$pkg.form 2>/dev/null)" = "$form" ]; then
      echo "step: install $label"
      if "$P" --tool player-put megler.$pkg "$P" > $BARS/$pkg.txt 2>&1; then
        cat $BARS/$pkg.txt
        echo "$ver $(cat app/native/version.txt 2>/dev/null)" > $LIB/$pkg.home
        echo "done: home $pkg"
        exit 0
      fi
      cat $BARS/$pkg.txt
    fi
    echo "step: make $label"
    home_bar $BARS/$pkg.bar || fail "make $label"
    echo "step: install $label"
    "$P" --tool install $BARS/$pkg.bar > $BARS/$pkg.txt 2>&1
    cat $BARS/$pkg.txt
    rm -f $BARS/$pkg.bar $LIB/$pkg.form
    grep -q 'result::success' $BARS/$pkg.txt || fail "install $label: $(grep -E 'result|error|root' $BARS/$pkg.txt | sed -n 1p)"
    [ -n "$form" ] && echo "$form" > $LIB/$pkg.form
    # (The app's version, and the Megler that made its BAR: "Update All" makes again what an older Megler made.)
    echo "$ver $(cat app/native/version.txt 2>/dev/null)" > $LIB/$pkg.home
    # (How it was made to be in the background, for the library to make it again when the setting changes.)
    if [ -n "$rests" ]; then echo rest > $LIB/$pkg.background; else rm -f $LIB/$pkg.background; fi
    apps_list
    echo "done: home $pkg"
    ;;
  uninstall)
    pkg=$1
    echo "step: uninstall $pkg"
    "$P" --tool uninstall megler.$pkg
    rm -f $LIB/$pkg.home $LIB/$pkg.background
    # (Its code compiled ahead of time: src/Compile.cpp.)
    rm -rf $M/aot/$pkg $M/aot/$pkg.wanted $M/aot/$pkg.framework $M/aot/$pkg.light $M/aot/$pkg.failed
    apps_list
    echo "done: uninstall $pkg"
    ;;
  home-same)
    # After an update of Megler: of these packages those whose app on the home screen is of a BAR of the same form as Megler makes now. They need its new player alone, and have
    # had that since the step of the Android root (players). Each is said, and has the new Megler's number; the library makes the others again.
    [ "$(cat $M/bin/players.txt 2>/dev/null)" = "$(cat app/native/version.txt)" ] && for pkg in $1; do
      [ -f $APKS/$pkg.apk ] && [ -f $LIB/$pkg.home ] && [ -s $LIB/$pkg.form ] || continue
      home_of
      [ "$(home_bar - | sed -n 's/^form: //p')" = "$(cat $LIB/$pkg.form)" ] || continue
      echo "$ver $(cat app/native/version.txt)" > $LIB/$pkg.home
      echo "same: $pkg"
    done
    echo "done: home-same"
    ;;
  remove)
    pkg=$1
    if [ -f $LIB/$pkg.home ]; then
      echo "step: uninstall $pkg"
      "$P" --tool uninstall megler.$pkg
    fi
    # (*.arsc: its resource table without the languages nobody asked for, kept beside it by core/src/drivers/mg_java.c.)
    rm -rf $APKS/$pkg.apk $APKS/$pkg.apk.splits $APKS/$pkg.apk.*.arsc $LIB/$pkg.json $LIB/$pkg.png $LIB/$pkg.home $LIB/$pkg.form $LIB/$pkg.background $APPS/$pkg.png \
      $M/aot/$pkg $M/aot/$pkg.wanted $M/aot/$pkg.framework $M/aot/$pkg.light $M/aot/$pkg.failed $STORAGE/put-data/$pkg $M/shared-files/$pkg
    brought_told
    apps_list
    echo "done: remove $pkg"
    ;;
  clear-data-now)
    # An app taken out of the library: its data in Megler's storage goes now, not at a next start it will not have.
    # (clear-data's ask is for an app that stays. This is the app's whole folder in the storage: its private data, its
    # own Android/data and Android/obb, its caches.)
    pkg=$1
    # (Only a package's name: with none, or with a way out of the folder in it, this would be every app's data.)
    case $pkg in ""|.*|*/*|*[!A-Za-z0-9._]*) fail "clear-data-now: not a package: $pkg" ;; esac
    echo "step: clear-data-now $pkg"
    rm -rf "$STORAGE/apps/$pkg" "$STORAGE/clear-data/$pkg" "$STORAGE/clear-cache/$pkg"
    echo "done: clear-data-now $pkg"
    ;;
  clear-data|clear-cache)
    "$P" --tool $op $STORAGE "$1" || fail "$op $1"
    echo "done: $op $1"
    ;;
  launch)
    # As root, by the launcher (when the app's invoke target does not answer).
    # (Not an app of the phone's: taken off the home screen by the phone itself, which tells nobody. It is no app of the home screen's then, and the library puts it there anew.)
    "$P" --tool launch megler.$1; r=$?
    if [ $r = 3 ]; then rm -f $LIB/$1.home; fail "not-home $1"; fi
    [ $r = 0 ] || fail "launch $1"
    echo "done: launch $1"
    ;;
  push)
    # The notifications of closed apps (src/ClosedApps.cpp): Megler Notifications put on the phone, where it is not there or is another Megler's, or taken off it. What the phone's
    # installer refused is not tried again until there is another.
    mkdir -p $M/push
    have=$(ls -d /apps/megler.push.testDev_* 2>/dev/null | sed -n 1p)
    if [ "$1" = off ]; then
      [ -n "$have" ] && { echo "step: uninstall -"; "$P" --tool uninstall megler.push; }
      rm -f $M/push/installed.txt $M/push/refused.txt $M/push/state.txt
    else
      new=$(cat app/native/megler-push.txt 2>/dev/null)
      if [ -z "$have" ] || [ "$(cat $M/push/installed.txt 2>/dev/null)" != "$new" ]; then
        [ "$(cat $M/push/refused.txt 2>/dev/null)" = "$new" ] && fail "Megler Notifications was refused by the phone's installer before"
        echo "step: install Megler Notifications"
        # (A copy that the installer may read: the package's own files are Megler's alone.)
        cp app/native/megler-push.bar $M/push/megler-push.bar && chmod 644 $M/push/megler-push.bar || fail "no room for Megler Notifications"
        "$P" --tool install $M/push/megler-push.bar > $M/push/install.txt 2>&1
        rm -f $M/push/megler-push.bar
        cat $M/push/install.txt
        if ! grep -q 'result::success' $M/push/install.txt; then
          grep 'result::' $M/push/install.txt | grep -q -v Errno && echo "$new" > $M/push/refused.txt
          fail "Megler Notifications not installed: $(grep -E 'result|error|root' $M/push/install.txt | sed -n 1p)"
        fi
        echo "$new" > $M/push/installed.txt
      fi
    fi
    echo "done: push $1"
    ;;
  push-open)
    "$P" --tool launch megler.push || fail "launch megler.push"
    echo "done: push-open -"
    ;;
  root-check)
    "$P" --tool root-check
    echo "done: root-check -"
    ;;
  android-root)
    # The Android root out of the library's own package, when the one in the shared folder is not this library's.
    # (Root's folder, root's marker: the library's user cannot write it.)
    [ -f $M/android/.nomedia ] || "$P" --tool root ": > '$M/android/.nomedia'" > /dev/null 2>&1
    stamp=$(cat app/native/android-root.stamp 2>/dev/null)
    # (A package without the root -- a library-only one, MEGLER_BB10_NO_ROOT: the root the phone has stays, whatever stamp the package names. The
    # 2026-12-30 build 90 carried a stamp of a root it did not carry and every start failed "android root not unpacked".)
    if [ ! -f app/native/android-root.tar ]; then
      [ -s $M/android/.megler-stamp ] || fail "no Android root in the package or on the phone"
      players
      echo "done: android-root -"
      exit 0
    fi
    [ -n "$stamp" ] || fail "no android-root.stamp in the package"
    [ "$(cat $M/android/.megler-stamp 2>/dev/null)" = "$stamp" ] && { players; echo "done: android-root -"; exit 0; }
    echo "step: android"
    # (Where the root in use is whole, what a newer one has otherwise is changed in it: ten to thirty files of 725, some seconds and not forty. app/bb10/untar.c, player_root_update.)
    if [ -s $M/android/.megler-stamp ] && [ -f app/native/android-large.txt ] &&
       "$P" --tool root-update "$(pwd)/app/native/android-root.tar" "$(pwd)/app/native/android-large" app/native/android-large.txt $M/android; then
      echo "$stamp" > $M/android/.megler-stamp
      players
      echo "done: android-root -"
      exit 0
    fi
    # (A folder that was renamed may be found by the name it had for as long as the phone runs: at the second update since the phone's start "android.new" was the root in use, and was taken away as what an update that ended half way
    # had left, all apps' root with it -- the Leap, 2026-12-28. So no such name is used twice, and what is left over is what the folder's own list has.)
    for d in $(ls -a $M | grep -E '^android\.(new|old)'); do rm -rf "$M/$d"; done
    new=$M/android.new.$$
    old=$M/android.old.$$
    mkdir -p $new
    tarfile=$(pwd)/app/native/android-root.tar
    # (By the player, which gives a file that the root before has too a second name in the new one and unpacks the others: app/bb10/untar.c. Only of a root that came to its end.)
    had=$M/android
    [ -s $had/.megler-stamp ] || had=
    "$P" --tool untar $tarfile $new $had || {
      rm -rf $new
      new=$new.tar
      mkdir -p $new
      (cd $new && tar -xf $tarfile)
    } || fail "android root not unpacked"
    # (Its large files are the package's own, by second names: tools/bb10-root-split.py.)
    [ ! -f app/native/android-large.txt ] || "$P" --tool links "$(pwd)/app/native/android-large" app/native/android-large.txt $new || fail "android root not unpacked"
    echo "$stamp" > $new/.megler-stamp
    [ -d $M/android ] && mv $M/android $old
    # (The phone's file system may go on finding a renamed folder by its old name for as long as the folder is there: the new one would be put into it, and
    # go with it. Seen on the Leap, 2026-12-27, with the services' folder; what brings it about is not known, probe/renamedir.c.)
    [ -e $M/android ] && rm -rf $old
    mv $new $M/android || fail "android root not in place"
    [ "$(cat $M/android/.megler-stamp 2>/dev/null)" = "$stamp" ] || fail "android root not in place"
    players
    rm -rf $old
    echo "done: android-root -"
    ;;
  bundled)
    # What Megler brings, as the W10M package's bitgapps and platform-apps: mgcagent's metadata-only GMS manifest (services/
    # mgcagent-gms.apk; the shared mgcagent daemon serves GmsCore) and the Google Services Framework for the apps, from this
    # package (google/, tools/build-library-qnx.sh) or, for one made without them, bundled/; Android's own Settings (in this
    # package) put in the library once.
    # And the program that tells the apps' players of the phone's text messages and calls (bin/, app/bb10-phone).
    mkdir -p $M/services $M/bundled $M/bin
    if [ -f app/native/megler-phonewatch ] && [ "$(cat $M/bin/version.txt 2>/dev/null)" != "$(cat app/native/version.txt)" ]; then
      cp app/native/megler-phonewatch $M/bin/megler-phonewatch.new && chmod 755 $M/bin/megler-phonewatch.new &&
        mv -f $M/bin/megler-phonewatch.new $M/bin/megler-phonewatch && cat app/native/version.txt > $M/bin/version.txt
    fi
    # (The package this Megler updated itself from, 200 MB twice: the Megler that put it there was ended by the installer before it could take it away.)
    own=Megler_$(cat app/native/version.txt)_BB10.bar
    if [ -f /accounts/1000/shared/misc/megler/ota/$own ]; then
      echo "taken away: ota/$own"
      rm -f /accounts/1000/shared/misc/megler/ota/$own
      "$P" --tool root "rm -f /var/rootdata/$own"
    fi
    # (bundled/ is where the kits of 0.1.0.50 and 0.1.0.51 put the four of them: what this package has too is not kept twice.)
    for f in app/native/google/*.apk; do
      [ -f "$f" ] && [ -f $M/bundled/${f##*/} ] && rm -f $M/bundled/${f##*/}
    done
    for pair in MgcAgentGms.apk:mgcagent-gms.apk GoogleServicesFramework.apk:gsf.apk; do
      from=$(pwd)/app/native/google/${pair%%:*}
      [ -f "$from" ] || from=$M/bundled/${pair%%:*}
      to=$M/services/${pair##*:}
      [ -f "$from" ] || continue
      if [ "$(ls -l "$from" | sed 's/  */ /g' | cut -d' ' -f5)" != "$(ls -l "$to" 2>/dev/null | sed 's/  */ /g' | cut -d' ' -f5)" ]; then
        echo "step: copy ${pair%%:*}"
        # (a second name of the file, as in take; the one of a try cut short is taken away first: a copy would be written through it)
        rm -f "$to.new"
        { named "$from" "$to.new" || cp "$from" "$to.new"; } && { chmod a+r "$to.new" 2>/dev/null; mv "$to.new" "$to"; }
      fi
    done
    if [ -f app/native/platform-apps/AndroidSettings.apk ] && [ ! -f $LIB/android-settings.offered ]; then
      import_file app/native/platform-apps/AndroidSettings.apk && echo "$(date)" > $LIB/android-settings.offered
    fi
    # (Once for each Megler: its package's files are new ones, whatever is in them. The two of a size are read through, a quarter of a minute in all.)
    if [ "$(cat $M/services/once.txt 2>/dev/null)" != "$(cat app/native/version.txt)" ]; then
      here=$(pwd)/app/native
      once $here/google/PrebuiltGmsCore.apk $APKS/com.google.android.gms.apk
      once $here/google/Phonesky.apk $APKS/com.android.vending.apk
      once $here/google/MgcAgentGms.apk $M/services/mgcagent-gms.apk
      once $here/google/GoogleServicesFramework.apk $M/services/gsf.apk
      once $here/platform-apps/AndroidSettings.apk $APKS/com.android.settings.apk
      brought_told anew
      cat app/native/version.txt > $M/services/once.txt
    fi
    brought_told
    # (the phone's apps described for the others: a library of before wrote no activities.json and services.json)
    apps_list
    echo "done: bundled -"
    ;;
  self-install)
    # A newer Megler's BAR, downloaded from GitHub: installed over this one (the installer ends the library as it does).
    echo "step: install Megler"
    "$P" --tool install "$1" > $M/ota/install.txt 2>&1
    cat $M/ota/install.txt
    grep -q 'result::success' $M/ota/install.txt || fail "Megler not installed: $(grep -E 'result|error|root' $M/ota/install.txt | sed -n 1p)"
    echo "done: self-install -"
    ;;
  put-in-place)
    # A newer Megler's files that are others than this one's, made by the update (the player's, update.c), where this one's are. BB10's installer has four minutes for the whole package.
    echo "step: install Megler"
    "$P" --tool put-in-place "$1" "${P%/native/megler-player}" > $M/ota/install.txt 2>&1
    cat $M/ota/install.txt
    grep -q 'result::success' $M/ota/install.txt || fail "Megler not installed: $(grep -E 'error|root' $M/ota/install.txt | sed -n 1p)"
    rm -rf "$1"
    echo "done: put-in-place -"
    ;;
  data-zip|sdcard-zip|sdcard-remove)
    # An app's data from a ZIP (a game's OBB, its Android/data), a ZIP into /sdcard, or what that put there taken away:
    # "<package>|<zip>|<folder in /sdcard>" (the player's tools; the core's answer as a JSON line after "result: ").
    OLDIFS=$IFS
    IFS='|'
    set -- $1
    IFS=$OLDIFS
    pkg=$1
    echo "step: zip $2"
    case $op in
      data-zip) "$P" --tool data-zip "$2" $STORAGE $pkg || fail "the ZIP was not installed" ;;
      sdcard-zip) "$P" --tool sdcard-zip "$2" $STORAGE $pkg "$3" || fail "the ZIP was not installed" ;;
      sdcard-remove) "$P" --tool sdcard-installed $STORAGE $pkg remove || fail "not removed" ;;
    esac
    echo "done: $op $pkg"
    ;;
  probe)
    # Settings' Probe: how Android code can run on this phone, measured, into logs/megler-probe.log.
    echo "step: probe -"
    mkdir -p $M/logs
    "$P" --tool probe $STORAGE 2>/dev/null > $M/logs/megler-probe.log
    echo "probe ended: $?" >> $M/logs/megler-probe.log
    echo "done: probe -"
    ;;
  save-logs)
    # Every log of Megler's into one archive in Downloads, for a report.
    # (A ZIP: GitHub takes no .tar with an issue. It is in Downloads once it is whole: one that was still being written was sent, cut off after its first eight files.)
    out=/accounts/1000/shared/downloads/megler-logs-$(date +%Y%m%d-%H%M%S)
    rm -f $M/.megler-logs.part
    if "$P" --tool pack $M/.megler-logs.part $M logs library settings.ini push/push.log push/push.prev.log push/state.txt 2>/dev/null; then out=$out.zip; else
      out=$out.tar
      (cd $M && tar -cf .megler-logs.part logs library settings.ini 2>/dev/null)
    fi
    mv $M/.megler-logs.part $out || fail "logs not saved"
    echo "saved: $out"
    echo "done: save-logs -"
    ;;
  *)
    fail "what is $op?"
    ;;
esac
