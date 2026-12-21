#!/bin/sh
# Stand-in for crosvm in the helper tests: run behaves according to --fake, the other subcommands touch files next to the control socket.
cmd="$1"
shift
case "$cmd" in
stop)
    : > "$(dirname "$1")/stop.flag"
    exit 0
    ;;
suspend | resume)
    d="$(dirname "$1")"
    if [ -e "$d/fail_ctl" ]; then
        echo "crosvm: no such device" >&2
        exit 1
    fi
    echo "$cmd" >> "$d/ctl.log"
    exit 0
    ;;
run) ;;
*) exit 2 ;;
esac
mode=sleep
while [ $# -gt 0 ]; do
    if [ "$1" = "--fake" ]; then
        mode="$2"
        shift
    fi
    shift
done
rm -f stop.flag
pwd > cwd.txt
echo "fake crosvm up mode=$mode"
case "$mode" in
exit0) exit 0 ;;
exit3)
    echo "boom: disk image missing"
    exit 3
    ;;
reset) exit 32 ;;
ignore)
    trap '' TERM INT
    while :; do sleep 0.1; done
    ;;
children)
    sleep 300 &
    echo $! > child.pid
    ;;
esac
while [ ! -e stop.flag ]; do sleep 0.1; done
exit 0
