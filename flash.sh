#!/bin/sh
# 使い方: ./flash.sh [720|480] <シリアルポート> [tab5|tab5x]
# 例: ./flash.sh 720 /dev/cu.usbmodem101
# firmware/<tab5|tab5x>-<720|480>.bin を 0x0 に書き込む。esptool (pip install esptool) が必要。
set -e
size=${1:-720}
port=$2
variant=${3:-tab5}
cd "$(dirname "$0")"
bin=firmware/$variant-$size.bin
if [ -z "$port" ] || [ ! -f "$bin" ]; then
    echo "usage: $0 [720|480] <port> [tab5|tab5x]  (firmware/tab5-720.bin などが必要)" >&2
    exit 1
fi
esptool --chip esp32p4 -p "$port" write-flash 0x0 "$bin"
