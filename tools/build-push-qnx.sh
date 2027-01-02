#!/bin/bash
# Builds megler-push (app/bb10-push: the messages Google sends to apps that are closed) for BlackBerry 10 and its package, build/push-qnx/megler-push.bar, which
# tools/build-library-qnx.sh puts into Megler's own. Needs BearSSL (tools/build-bearssl-qnx.sh): Google's server asks for TLS 1.2.
#
#   tools/build-push-qnx.sh <version>
set -e
cd "$(dirname "$0")/.."
ROOT="${BBNDK_ROOT:-C:/Users/User/bbndk-10.3.1}"
export QNX_HOST="$ROOT/host_10_3_1_12/win32/x86"
export QNX_TARGET="$ROOT/target_10_3_1_995/qnx6"
export QNX_CONFIGURATION="$ROOT/bbndk-config"
export PATH="$QNX_HOST/usr/bin:$PATH"
QCC="$QNX_HOST/usr/bin/qcc.exe -V4.8.3,gcc_ntoarmv7le"
OUT=build/push-qnx
mkdir -p $OUT
[ -f build/bearssl/qnx/libbearssl.a ] || { echo "no build/bearssl/qnx/libbearssl.a: tools/build-bearssl-qnx.sh" >&2; exit 1; }
$QCC -Wc,-std=gnu11 -D_QNX_SOURCE -DMG_HAVE_BEARSSL=1 -Ibuild/bearssl/bearssl-0.6/inc -O2 -Wall -o $OUT/megler-push app/bb10-push/push.c app/bb10-push/hub.c app/bb10/fetch.c app/bb10/root.c build/bearssl/qnx/libbearssl.a -lbps -lunifieddatasourcec -lsocket -lm
"$QNX_HOST/usr/bin/ntoarm-strip.exe" -o $OUT/megler-push.stripped $OUT/megler-push
python tools/make-push-bar.py $OUT/megler-push.stripped app/bb10-library/icon.png "${1:-0.0.0.1}" $OUT/megler-push.bar
