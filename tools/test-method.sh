#!/bin/bash
# test-method.sh <the BlackBerry 10 NDK's usr/include>: builds and runs tools/test-method.c on a PC (Linux, WSL). Of the NDK only the words of Screen, BPS and the clipboard are taken.
set -e
N=${1:?the folder qnx6/usr/include of the NDK}; H=$(cd "$(dirname "$0")/.." && pwd); D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT
mkdir -p "$D/inc/sys"
cp -r "$N/screen" "$N/bps" "$N/clipboard" "$D/inc/"
cp "$N/sys/keycodes.h" "$D/inc/sys/"
cp "$N/bbndk.h" "$N/unicode.h" "$D/inc/"
printf '#include <sys/cdefs.h>\n#include <stdint.h>\n#include <time.h>\n#include <errno.h>\ntypedef uint32_t _Uint32t;\ntypedef int32_t _Int32t;\ntypedef uint64_t _Uint64t;\n' > "$D/inc/sys/platform.h"
for f in process.h sys/neutrino.h; do echo '#include <sys/platform.h>' > "$D/inc/$f"; done
gcc -std=gnu11 -g -fsanitize=address,undefined -Wall -Wno-unused-function -ffunction-sections -Wl,--gc-sections -I"$D/inc" -I"$H/app/bb10" -I"$H/core/include" -o "$D/t" "$H/tools/test-method.c" -lpthread
# (A phone each.)
bad=0
for p in words kinds change none default missing refused unopened unheard hung silent slow keys; do "$D/t" $p || bad=1; done
exit $bad
