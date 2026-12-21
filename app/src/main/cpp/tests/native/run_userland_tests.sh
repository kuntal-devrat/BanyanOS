#!/bin/sh
# Builds the userland gate probe, the loader runner and guest programs on the host, then checks every result. Needs gcc, no root.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
cpp="$here/../.."
out="${VINE_TEST_OUT:-$(mktemp -d)}"
mkdir -p "$out"

flags="-std=gnu11 -g -Wall -Wextra -Wpedantic -Wshadow -Werror -fno-stack-protector"
engine="$cpp/userland/gate.c $cpp/userland/loader.c"

if command -v aarch64-linux-gnu-gcc > /dev/null 2>&1 && echo '#include <errno.h>' | aarch64-linux-gnu-gcc -E -x c - > /dev/null 2>&1; then
    aarch64-linux-gnu-gcc $flags -O2 $engine "$cpp/userland/probe_main.c" -lpthread -o "$out/vu_probe_aarch64"
    aarch64-linux-gnu-gcc $flags -O2 $engine "$cpp/userland/urun_main.c" -o "$out/vine_urun_aarch64"
    echo "aarch64 build ok (not run)"
else
    echo "aarch64 cross build skipped (no cross compiler or no arm64 C headers)"
fi

status=0
gate_ok=1
for level in O2 O0; do
    gcc $flags "-$level" $engine "$cpp/userland/probe_main.c" -lpthread -o "$out/vu_probe_$level"
    "$out/vu_probe_$level" > "$out/result_$level.txt" || true
    "$out/vu_probe_$level" blocked > "$out/blocked_$level.txt" || true
    if grep -q '^seccomp_trap=0' "$out/result_$level.txt" || grep -q '^gate_install=seccomp' "$out/result_$level.txt"; then
        echo "SKIP $level: this host does not allow seccomp traps"
        gate_ok=0
        continue
    fi
    if grep -q '=fail' "$out/result_$level.txt" || ! grep -q '^result=pass' "$out/result_$level.txt"; then
        echo "FAIL $level"
        cat "$out/result_$level.txt"
        status=1
    elif ! grep -q '^result=pass' "$out/blocked_$level.txt" || ! grep -q '^inherited_sigmask=0*1204$' "$out/blocked_$level.txt"; then
        echo "FAIL $level with signals blocked at exec, as ART leaves them"
        cat "$out/blocked_$level.txt"
        status=1
    else
        echo "PASS $level ($(grep -c '^check\..*=ok' "$out/result_$level.txt") checks, also with SIGUSR1 blocked at exec)"
    fi
done

[ "$gate_ok" = 1 ] || exit "$status"

gcc $flags -O2 $engine "$cpp/userland/urun_main.c" -o "$out/vine_urun"
guests=""
if gcc -std=gnu11 -O2 "$here/userland_guest.c" -lpthread -o "$out/guest_dyn" 2> /dev/null; then guests="$guests dyn"; fi
if gcc -std=gnu11 -O2 -static "$here/userland_guest.c" -lpthread -o "$out/guest_static" 2> /dev/null; then guests="$guests static"; fi
if gcc -std=gnu11 -O2 -static-pie "$here/userland_guest.c" -lpthread -o "$out/guest_spie" 2> /dev/null; then guests="$guests spie"; fi
if [ -z "$guests" ]; then
    echo "SKIP loader: no guest program could be built"
    exit "$status"
fi

total=0
bad=0
expect() {
    label=$1
    want=$2
    want_rc=$3
    shift 3
    total=$((total + 1))
    { if got=$("$@" 2> "$out/stderr.txt"); then rc=0; else rc=$?; fi; } 2> /dev/null
    if [ "$got" != "$want" ] || [ "$rc" != "$want_rc" ]; then
        bad=$((bad + 1))
        echo "FAIL loader $label: want rc=$want_rc, got rc=$rc"
        echo "  want: $want"
        echo "  got:  $got"
        head -n 5 "$out/stderr.txt" | sed 's/^/  stderr: /'
    fi
}

urun="$out/vine_urun"
for kind in $guests; do
    g="$out/guest_$kind"
    expect "$kind basic" "exe=$g random=1 clktck=100 secure=0" 0 "$urun" "$g" basic
    expect "$kind thread" "thread=42" 0 "$urun" "$g" thread
    expect "$kind signal" "signal=1" 0 "$urun" "$g" signal
    expect "$kind signal with ART mask" "signal=1" 0 "$g" launch "$urun" "$g" signal
    expect "$kind mmap" "mmap=ok" 0 "$urun" "$g" mmap
    expect "$kind fork" "$(printf 'child\nfork=5')" 0 "$urun" "$g" fork
    expect "$kind exec self" "$(printf 'execself=second\nexecself=9')" 0 "$urun" "$g" execself
    expect "$kind close on exec" "cloexec reused=1 keep=1" 0 "$urun" "$g" cloexec
    expect "$kind exec with threads" "threadexec errno=38" 0 "$urun" "$g" threadexec
    expect "$kind signal handlers reset" "" 138 "$urun" "$g" sigreset
    if [ -x /bin/echo ]; then
        expect "$kind posix_spawn" "$(printf 'spawned\nspawn=0 status=0')" 0 "$urun" "$g" spawn
    fi
    if [ -x /bin/sh ]; then
        expect "$kind system" "$(printf 'from-system\nsystem=0')" 0 "$urun" "$g" system
    fi
done

if [ -x /bin/sh ] && [ -x /bin/echo ] && [ -x /usr/bin/tr ]; then
    expect "shell pipeline and exec" "$(printf 'ONE\nn1\nn2\ndone')" 0 "$urun" /bin/sh -c 'echo one | tr a-z A-Z; for i in 1 2; do /bin/echo n$i; done; exec /bin/echo done'
    printf '#!/bin/sh\necho script-ok "$1"\n' > "$out/hello.sh"
    chmod +x "$out/hello.sh"
    expect "shebang script" "script-ok arg" 0 "$urun" "$out/hello.sh" arg
fi
expect "missing program" "" 127 "$urun" "$out/does-not-exist"

if [ "$bad" -gt 0 ]; then
    echo "FAIL loader ($bad of $total guest checks)"
    status=1
else
    echo "PASS loader ($total guest checks, builds:$guests)"
fi
exit "$status"
