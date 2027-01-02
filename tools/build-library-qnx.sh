#!/usr/bin/env bash
# Builds Megler's library app for BlackBerry 10 (app/bb10-library) and its BAR, build/library-qnx/Megler_<version>_BB10.bar:
# the Cascades app, the player (tools/build-player-qnx.sh, stripped) and its library steps (megler-lib.sh), the W10M
# shell's texts, and the Android root (build/android-root.tar, tools/bb10-android-root.sh) which the app unpacks into
# Megler's shared folder at its first start. A development-mode BAR, unsigned: a rooted phone in Development Mode installs
# it (tools/kit-bb10, or tools/bb10-ssh.sh and the installer's PPS as tools/bb10-install-apk.sh does).
#
#   tools/build-library-qnx.sh            builds; the build number is app/bb10-library/build-number.txt, raised by one
#   MEGLER_BB10_NO_ROOT=1                 leaves the Android root out (a small BAR, for a phone that has it already)
#   MEGLER_BB10_GOOGLE=<folder>           Google's APKs for armeabi-v7a, unchanged, as the packages of Megler for Windows 10 Mobile have them: PrebuiltGmsCore.apk (Google Play
#                                         services), Phonesky.apk (Google Play Store), GoogleServicesFramework.apk, and MicroGGmsCore.apk (microG's Google Play services);
#                                         build/google by default. Without that folder: a BAR without Google Play, 280 MB smaller. The library ships only
#                                         a metadata-only GMS manifest APK (MgcAgentGms.apk) made from MicroGGmsCore.apk: mgcagent serves GmsCore.
set -euo pipefail
NDK="${BBNDK_ROOT:-C:/Users/User/bbndk-10.3.1}"
export QNX_HOST="$NDK/host_10_3_1_12/win32/x86"
export QNX_TARGET="$NDK/target_10_3_1_995/qnx6"
export QNX_CONFIGURATION="$NDK/bbndk-config"
export PATH="$QNX_HOST/usr/bin:$PATH"
QCC="$QNX_HOST/usr/bin/qcc.exe -V4.8.3,gcc_ntoarmv7le"
MOC="$QNX_HOST/usr/bin/moc.exe"

HERE="$(cd "$(dirname "$0")/.." && pwd)"
cd "$HERE"
SRC=app/bb10-library
OUT=build/library-qnx
OBJ=$OUT/obj
STAGE=$OUT/stage
LOG=$OUT/errors.log
mkdir -p "$OBJ"
: > "$LOG"

[ -f build/player-qnx/megler-player ] || { echo "no build/player-qnx/megler-player: run tools/build-player-qnx.sh" >&2; exit 1; }

BUILD=$(( $(cat $SRC/build-number.txt 2>/dev/null || echo 0) + 1 ))
VERSION=0.1.0
echo $BUILD > $SRC/build-number.txt

I="$QNX_TARGET/usr/include"
CXXF="-lang-c++ -O2 -g -Wall -Wno-unused-parameter -D_QNX_SOURCE -DQT_NO_DEBUG -DQT_DECLARATIVE_LIB -DQT_GUI_LIB -DQT_CORE_LIB -DQT_SHARED
  -I$I -I$I/qt4 -I$I/qt4/QtCore -I$I/qt4/QtGui -I$I/qt4/QtDeclarative -I$I/qt4/QtScript -I$I/qt4/QtNetwork -I$SRC/src"

"$MOC" -DQT_NO_DEBUG -I$SRC/src $SRC/src/Library.hpp -o $OBJ/moc_Library.cpp 2>>"$LOG" || { echo "moc failed"; tail "$LOG"; exit 1; }
fails=0
for s in $SRC/src/main.cpp $SRC/src/Library.cpp $SRC/src/LibraryMore.cpp $SRC/src/Defaults.cpp $SRC/src/FreeSpace.cpp $SRC/src/Compile.cpp $SRC/src/ClosedApps.cpp $OBJ/moc_Library.cpp; do
	o=$OBJ/$(basename "${s%.cpp}").o
	if ! $QCC $CXXF -c "$s" -o "$o" 2>>"$LOG"; then echo "FAIL $s"; fails=$((fails+1)); fi
done
[ $fails -eq 0 ] || { grep -E "error" "$LOG" | head -30; exit 1; }
L="$QNX_TARGET/armle-v7/usr/lib"
# The NDK as unpacked on Windows has no libcpp.so link to Dinkum's libcpp.so.4 (Qt's C++ library on BB10): a copy here.
mkdir -p $OUT/lib
[ -f $OUT/lib/libcpp.so ] || cp "$QNX_TARGET/armle-v7/lib/libcpp.so.4" $OUT/lib/libcpp.so
$QCC -lang-c++ -o $OUT/megler-library $OBJ/*.o -L$OUT/lib -L$L -L$L/qt4/lib -lbbcascades -lbbcascadespickers -lbbsystem -lbbdata -lbbdevice -lbb \
	-lQtDeclarative -lQtScript -lQtSvg -lQtSql -lQtXmlPatterns -lQtXml -lQtGui -lQtNetwork -lQtCore -lm 2>>"$LOG" \
	|| { echo "LINK_FAIL"; tail -30 "$LOG"; exit 1; }
echo "LINK_OK $OUT/megler-library"

# megler-phonewatch (app/bb10-phone): the phone's text messages and calls for the players of the apps that may have them.
PW=app/bb10-phone
PWOBJ=$OUT/obj-phone
mkdir -p $PWOBJ
"$MOC" -DQT_NO_DEBUG $PW/Watch.hpp -o $PWOBJ/moc_Watch.cpp 2>>"$LOG" || { echo "moc failed"; tail "$LOG"; exit 1; }
for s in $PW/main.cpp $PWOBJ/moc_Watch.cpp; do
	$QCC $CXXF -I$PW -c "$s" -o "$PWOBJ/$(basename "${s%.cpp}").o" 2>>"$LOG" || { echo "FAIL $s"; grep -E "error" "$LOG" | head -30; exit 1; }
done
# (Git Bash would make a Windows path of the phone's own)
MSYS2_ARG_CONV_EXCL="-Wl,-rpath" $QCC -lang-c++ -o $OUT/megler-phonewatch $PWOBJ/*.o -L$OUT/lib -L$L -L$L/qt4/lib -Wl,-rpath,/usr/lib/qt4/lib -lbbpim -lbbsystem -lQtCore -lm 2>>"$LOG" \
	|| { echo "LINK_FAIL"; tail -30 "$LOG"; exit 1; }
echo "LINK_OK $OUT/megler-phonewatch"

rm -rf "$STAGE"
mkdir -p "$STAGE"
"$QNX_HOST/usr/bin/ntoarm-strip.exe" -o "$STAGE/megler-library" "$OUT/megler-library"
"$QNX_HOST/usr/bin/ntoarm-strip.exe" -o "$STAGE/megler-player" build/player-qnx/megler-player
"$QNX_HOST/usr/bin/ntoarm-strip.exe" -o "$STAGE/megler-phonewatch" "$OUT/megler-phonewatch"
# Megler Notifications (app/bb10-push), a package of its own that the library puts on the phone; which one it is, by what is in it.
bash tools/build-push-qnx.sh "$VERSION.$BUILD" >>"$LOG" 2>&1 || { echo "FAIL megler-push"; tail -20 "$LOG"; exit 1; }
cp build/push-qnx/megler-push.bar "$STAGE/megler-push.bar"
cat app/bb10-push/*.c app/bb10/fetch.c app/bb10/root.c tools/make-push-bar.py | tr -d '\r' | sha256sum | cut -c1-16 > "$STAGE/megler-push.txt"
cp $SRC/megler-lib.sh $SRC/icon.png "$STAGE/"
sed -i 's/\r$//' "$STAGE/megler-lib.sh"
cp -r $SRC/assets "$STAGE/assets"
# Android's own Settings, which the library puts on the home screen once (the W10M package's platform-apps): AOSP 9's
# com.android.settings as tools/android9-unpack.sh settings makes it (MEGLER_SETTINGS_APK, else the build of the W10M checkout, MEGLER_W10M).
[ -f build/local.env ] && . build/local.env
SETTINGS_APK="${MEGLER_SETTINGS_APK:-${MEGLER_W10M:-../megler-w10m}/build/android9/apps/android-settings.apk}"
if [ -f "$SETTINGS_APK" ]; then
	mkdir -p "$STAGE/platform-apps"
	cp "$SETTINGS_APK" "$STAGE/platform-apps/AndroidSettings.apk"
else
	echo "(no $SETTINGS_APK: the BAR goes without Android Settings)"
	NO_SETTINGS=1
fi
GOOGLE="${MEGLER_BB10_GOOGLE:-build/google}"
if [ -d "$GOOGLE" ]; then
	mkdir -p "$STAGE/google"
	for a in PrebuiltGmsCore Phonesky GoogleServicesFramework MicroGGmsCore; do cp "$GOOGLE/$a.apk" "$STAGE/google/"; done
	# (Each the app its name says, and for this processor: Google Play services come in a variant for each.)
	python "${MEGLER_W10M:-../megler-w10m}/tools/bitgapps-check.py" armeabi-v7a "$STAGE/google" || exit 1
	# mgcagent serves GmsCore itself: the library carries only a metadata-only GMS manifest APK for package and component resolution.
	rm -f "$STAGE/google/MicroGGmsCore.apk"
	"${MEGLER_PYTHON:-python}" tools/gms-metadata-apk.py "$GOOGLE/MicroGGmsCore.apk" "$STAGE/google/MgcAgentGms.apk" || exit 1
else
	echo "(no $GOOGLE: the BAR goes without Google Play)"
	NO_GOOGLE=1
fi
echo "$VERSION.$BUILD" > "$STAGE/version.txt"
# (What the library itself is, its program, its pages, its script: an update that leaves it as it was goes on in the one that runs, LibraryMore.cpp, putInPlace.)
find $SRC/src $SRC/assets $SRC/megler-lib.sh -type f | LC_ALL=C sort | xargs sha256sum | tr -d '\\*' | sha256sum | cut -c1-32 > "$STAGE/library.form"
sed "s/@VERSION@/$VERSION/; s/@BUILD@/$BUILD/" $SRC/bar-descriptor.xml > "$STAGE/bar-descriptor.xml"
[ "${NO_SETTINGS:-0}" = 1 ] && sed -i '/platform-apps/d' "$STAGE/bar-descriptor.xml"
[ "${NO_GOOGLE:-0}" = 1 ] && sed -i '/path="google"/d' "$STAGE/bar-descriptor.xml"
if [ "${MEGLER_BB10_NO_ROOT:-0}" = 1 ] || [ ! -f build/android-root.tar ]; then
	[ -f build/android-root.tar ] || echo "(no build/android-root.tar: the BAR goes without the Android root -- tools/bb10-android-root.sh makes it)"
	sed -i '/android-root\|android-large/d' "$STAGE/bar-descriptor.xml"
	# (No stamp of a root the package does not carry: the app would look for android-root.tar and fail "android root not unpacked".)
	rm -f "$STAGE/android-root.stamp"
else
	# (Its large files as files, the others in a tar.)
	python tools/bb10-root-split.py build/android-root.tar "$STAGE" || exit 1
	# Its stamp: what the app compares with the shared folder's to know whether to unpack it again.
	(md5sum build/android-root.tar 2>/dev/null || certutil -hashfile build/android-root.tar MD5) | grep -o -E '^[0-9a-f]{32}|[0-9a-f]{32}' | sed -n 1p > "$STAGE/android-root.stamp"
fi
# The map of the blocks its files are of, by which the next Megler is downloaded in part (app/bb10/blocks.h): of the files as they are now, and a file of the package itself.
MAPPED=1
bash tools/bar-blocks.sh map "$STAGE" "$STAGE/blocks.map" || {
	echo "(the BAR goes without blocks.map: whoever has it installed downloads the next one whole)"
	MAPPED=0
	sed -i '/blocks.map/d' "$STAGE/bar-descriptor.xml"
}
BAR="Megler_${VERSION}.${BUILD}_BB10.bar"
(cd "$STAGE" && "$QNX_HOST/usr/bin/blackberry-nativepackager.bat" -package "../$BAR" -devMode bar-descriptor.xml) | grep -v "^$" || true
[ -f "$OUT/$BAR" ] || { echo "no BAR made" >&2; exit 1; }
# (The packager packs each file as one: written anew by those blocks.)
if [ $MAPPED = 1 ]; then bash tools/bar-blocks.sh pack "$OUT/$BAR" "$OUT/$BAR.blocks" && mv "$OUT/$BAR.blocks" "$OUT/$BAR" || { echo "the BAR could not be packed by blocks" >&2; exit 1; }; fi
echo "BAR_OK $OUT/$BAR $(du -k "$OUT/$BAR" | cut -f1) KB"
