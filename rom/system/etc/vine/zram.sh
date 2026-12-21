#!/system/bin/sh
# Sets up zram swap from ro.boot.vine.zram (size in MB, 0 or empty means none), the engine passes it on the kernel command line.
mb="$(getprop ro.boot.vine.zram)"
case "$mb" in ''|*[!0-9]*) exit 0 ;; esac
[ "$mb" -gt 0 ] || exit 0

mem_mb=0
while read -r key val unit; do
    [ "$key" = "MemTotal:" ] && { mem_mb=$((val / 1024)); break; }
done < /proc/meminfo
if [ "$mem_mb" -gt 0 ] && [ "$mb" -gt "$mem_mb" ]; then
    log -t vine-zram "asked for $mb MB, limiting to the $mem_mb MB of guest RAM"
    mb=$mem_mb
fi

sys=/sys/block/zram0
if [ ! -d "$sys" ] && [ -e /sys/class/zram-control/hot_add ]; then
    cat /sys/class/zram-control/hot_add > /dev/null 2>&1
fi
[ -d "$sys" ] || { log -t vine-zram "kernel has no zram, running without swap"; exit 0; }

dev=/dev/block/zram0
[ -b "$dev" ] || dev=/dev/zram0
if [ ! -b "$dev" ] && [ -r "$sys/dev" ]; then
    nums="$(cat "$sys/dev")"
    mkdir -p /dev/block
    mknod /dev/block/zram0 b "${nums%%:*}" "${nums##*:}" && dev=/dev/block/zram0
fi
[ -b "$dev" ] || { log -t vine-zram "no zram block device node"; exit 0; }

swapoff "$dev" > /dev/null 2>&1
echo 1 > "$sys/reset"
grep -q lz4 "$sys/comp_algorithm" 2>/dev/null && echo lz4 > "$sys/comp_algorithm"
echo $((mb * 1024 * 1024)) > "$sys/disksize" || { log -t vine-zram "cannot set size"; exit 1; }
mkswap "$dev" > /dev/null 2>&1 || { log -t vine-zram "mkswap failed"; exit 1; }
swapon "$dev" || { log -t vine-zram "swapon failed"; exit 1; }
echo 100 > /proc/sys/vm/swappiness 2>/dev/null
log -t vine-zram "$mb MB of zram swap on $dev"
