#!/usr/bin/env bash
set -euo pipefail
DEV="${1:-10MF8RG33K00073}"
PKG="com.hexadecinull.vineos.debug"
INST_DIR="files/instances/7c169c50-5c2c-4f3b-b33b-43dee8ee1331"

echo "=== BanyanOS Phone Benchmark ($DEV) ==="
echo "--- Processes ---"
adb -s "$DEV" shell 'ps -A | grep -E "vineos|banyan"'
echo "Count (libbanyan_a32.so):"
adb -s "$DEV" shell 'ps -A | grep -c libbanyan_a32 || true'

echo "--- Memory / kswapd0 ---"
adb -s "$DEV" shell 'top -b -n 1 -m 12 | grep -E "Mem:|Swap:|CPU:|vineos|banyan|kswapd"'

echo "--- GPU frame swaps ---"
adb -s "$DEV" logcat -d -s BanyanGpu:V | tail -n 25

echo "--- Guest Boot / ANR / Watchdog ---"
adb -s "$DEV" shell "run-as $PKG sh -c \"strings $INST_DIR/rootfs/dev/log/main | grep -iE 'Boot is finished|Displayed|FATAL|BanyanEGL|InputDispatcher' | tail -n 20\""
adb -s "$DEV" shell "run-as $PKG sh -c \"strings $INST_DIR/rootfs/dev/log/system | grep -iE 'Start proc|ANR|Watchdog|BOOT TIMEOUT' | tail -n 25\""
