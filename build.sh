#!/bin/sh
# 使い方: ./build.sh [720|480] [tab5|tab5x]
#   720 / 480    : 水槽を 1.5 倍 (720x720) / 等倍 (480x480) で表示
#   tab5 / tab5x : ESP32-P4 の版 (rev v1.x / rev v3.x)。省略時は tab5
# build-<組み合わせ>/ にビルドし、0x0 に書き込む 1 ファイル firmware/<組み合わせ>.bin を作る。
set -e
size=${1:-720}
variant=${2:-tab5}
case "$size" in 720) one=0;; 480) one=1;; *) echo "usage: $0 [720|480] [tab5|tab5x]" >&2; exit 1;; esac
case "$variant" in tab5|tab5x) ;; *) echo "usage: $0 [720|480] [tab5|tab5x]" >&2; exit 1;; esac
cd "$(dirname "$0")"
name=$variant-$size
dir=build-$name
idf.py -B "$dir" -D SDKCONFIG="$dir/sdkconfig" \
       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.$variant" \
       -D TAB5_VIEW_1X=$one build
mkdir -p firmware
(cd "$dir" && python -m esptool --chip esp32p4 merge_bin -o "../firmware/$name.bin" @flash_args)
echo "firmware/$name.bin"
