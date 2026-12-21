#!/bin/sh
# Compares each corpus program built for ARM (run by vinex) with the host build, usage: run_corpus.sh VINEX [OUTDIR]
set -e
here="$(cd "$(dirname "$0")" && pwd)"
vinex="$1"
out="${2:-/tmp/vine-xlate-corpus}"
mkdir -p "$out"
corpus="$here/corpus"

arm="--target=armv7a-linux-gnueabi -marm -mfloat-abi=soft -nostdlib -ffreestanding -fno-stack-protector -fuse-ld=lld -static -Wl,-e,_start -w"
fails=0
runs=0
for src in "$corpus"/c_*.c; do
    name="$(basename "$src" .c)"
    gcc -O2 -nostdlib -static -ffreestanding -fno-stack-protector -fno-pie -no-pie -mpopcnt -w -I"$corpus" "$src" "$corpus/rt.c" -o "$out/$name.native"
    set +e
    "$out/$name.native" > "$out/$name.expect" 2>&1
    echo $? >> "$out/$name.expect"
    set -e
    for opts in "-O0" "-O1" "-O2" "-O3" "-Os" "-O2 -mcpu=cortex-a15" "-O3 -mcpu=cortex-a9" "-O1 -mno-unaligned-access"; do
        tag="$(echo "$opts" | tr -d ' =-')"
        clang $arm $opts -I"$corpus" "$src" "$corpus/rt.c" "$corpus/rt_arm.c" -o "$out/$name.$tag.elf"
        set +e
        "$vinex" "$out/$name.$tag.elf" > "$out/$name.$tag.got" 2> "$out/$name.$tag.err"
        echo $? >> "$out/$name.$tag.got"
        set -e
        runs=$((runs + 1))
        if ! cmp -s "$out/$name.expect" "$out/$name.$tag.got"; then
            echo "corpus mismatch: $name ($opts)" >&2
            diff "$out/$name.expect" "$out/$name.$tag.got" | head -8 >&2
            head -3 "$out/$name.$tag.err" >&2
            fails=$((fails + 1))
        fi
    done
done
if [ "$fails" -ne 0 ]; then
    echo "$fails of $runs corpus runs differ from the host build" >&2
    exit 1
fi
echo "corpus: $runs runs match the host build"
