#!/system/bin/sh
# Repairs the guest network from the boot props, finds the virtio net device whatever name the kernel gave it.
ip_addr="$(getprop ro.boot.vine.net_ip)"
gw="$(getprop ro.boot.vine.net_gw)"
dns="$(getprop ro.boot.vine.net_dns)"
prefix="$(getprop ro.boot.vine.net_prefix)"
want="$(getprop ro.boot.vine.net_if)"
[ -n "$ip_addr" ] || exit 0
case "$prefix" in ''|*[!0-9]*) prefix=30 ;; esac

find_iface() {
    if [ -n "$want" ] && [ -d "/sys/class/net/$want" ]; then
        echo "$want"
        return
    fi
    for d in /sys/class/net/*; do
        drv="$(readlink "$d/device/driver" 2>/dev/null)"
        if [ "${drv##*/}" = "virtio_net" ]; then
            echo "${d##*/}"
            return
        fi
    done
    [ -d /sys/class/net/eth0 ] && echo eth0
}

i=0
iface=""
while [ $i -lt 20 ]; do
    iface="$(find_iface)"
    [ -n "$iface" ] && break
    sleep 1
    i=$((i + 1))
done
[ -n "$iface" ] || { log -t vine-net "no network device, running without network"; exit 0; }

ip link set "$iface" up
ip addr show dev "$iface" | grep -q "inet $ip_addr/" || ip addr add "$ip_addr/$prefix" dev "$iface"
if [ -n "$gw" ]; then
    ip route show default | grep -q . || ip route add default via "$gw" dev "$iface"
fi
if [ -n "$dns" ]; then
    setprop net.dns1 "$dns"
    setprop "net.$iface.dns1" "$dns"
fi
log -t vine-net "$iface $ip_addr/$prefix via ${gw:-none} dns ${dns:-none}"
