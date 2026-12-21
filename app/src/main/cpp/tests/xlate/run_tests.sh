#!/bin/sh
# Builds and runs the Vine Translate tests on the host (needs g++, gcc, clang, lld, optional python3 unicorn)
set -e
here="$(cd "$(dirname "$0")" && pwd)"
cpp="$here/../.."
out="${VINE_XLATE_OUT:-/tmp/vine-xlate-tests}"
fix="$out/fix"
mkdir -p "$fix"

arm="--target=armv7a-linux-gnueabi -nostdlib -ffreestanding -fuse-ld=lld -O1"
clang $arm -static -Wl,-e,_start "$here/guest/fixture_exe.c" -o "$fix/exe.elf"
clang $arm -marm -fPIC -shared -Wl,-Bsymbolic -w "$here/guest/fixture_a32.c" -o "$fix/liba32.so"
clang $arm -fPIC -shared -Wl,-soname,libdep.so "$here/guest/fixture_dep.c" -o "$fix/libdep.so"
for style in gnu sysv; do
    clang $arm -mtp=cp15 -fPIC -shared -Wl,--hash-style=$style -Wl,-soname,libfix.so \
        "$here/guest/fixture_lib.c" "$fix/libdep.so" -o "$fix/libfix_$style.so"
done
gcc -O1 -nostdlib -static -ffreestanding -fno-pie -no-pie "$here/guest/fixture_x64.c" -o "$fix/x64.elf"

core="$cpp/xlate/core"
a32="$cpp/xlate/a32"
cxx="g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -I$core -I$a32"
$cxx "$here"/unit/*.cpp "$core"/*.cpp "$a32"/*.cpp -lpthread -o "$out/test_xlate"
$cxx "$cpp/xlate/runner/vinex_run.cpp" "$core"/*.cpp "$a32"/*.cpp -lpthread -o "$out/vinex"

"$out/test_xlate" "$fix"

# vinex: a program for an ISA without a backend, bad paths and usage
set +e
"$out/vinex" "$fix/x64.elf" 2> "$out/vinex.err"
rc=$?
set -e
if [ "$rc" -ne 2 ] || ! grep -q "no CPU backend" "$out/vinex.err"; then
    echo "vinex must exit 2 with a missing backend message, got $rc" >&2
    cat "$out/vinex.err" >&2
    exit 1
fi
set +e
"$out/vinex" "$out/does-not-exist" 2> /dev/null
rc=$?
"$out/vinex" 2> /dev/null
rc2=$?
set -e
if [ "$rc" -ne 1 ] || [ "$rc2" -ne 64 ]; then
    echo "vinex error codes are wrong: $rc $rc2" >&2
    exit 1
fi
echo "vinex runner checks passed"

sh "$here/run_corpus.sh" "$out/vinex" "$out/corpus"

if python3 -c "import unicorn" 2> /dev/null; then
    g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=undefined -I$core -I$a32 \
        "$here/diff/a32_diff.cpp" "$core"/*.cpp "$a32"/*.cpp -lpthread -o "$out/a32_diff"
    python3 "$here/diff/a32_diff.py" "$out/a32_diff" --count "${VINE_XLATE_DIFF_COUNT:-30000}" --seed 7
    python3 "$here/diff/a32_diff.py" "$out/a32_diff" --count "${VINE_XLATE_DIFF_COUNT:-30000}" --seed 8 --classes media,misc,sync,cp15,branch
else
    echo "unicorn is not installed, skipping the differential test against it (pip install unicorn)"
fi
