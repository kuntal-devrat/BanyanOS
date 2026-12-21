#!/bin/sh
# Host tests for vinelinkd with gcc, ASan and UBSan, plus the AF_UNIX end to end run against a fake phone.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
link="$here/../../app/src/main/cpp/link"
cc="${CC:-gcc}"
base="${TMPDIR:-/tmp}"
[ "${#base}" -le 60 ] || base=/tmp
tmp="$(mktemp -d "$base/vl.XXXXXX")"
trap 'rm -rf "$tmp"' EXIT INT TERM
flags="-std=gnu99 -g -O1 -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined -DVINELINK_HOST_UNIX -I$here -I$link"
export ASAN_OPTIONS="detect_leaks=1:abort_on_error=0"
export UBSAN_OPTIONS="print_stacktrace=1"
export VL_TEST_TMP="$tmp"

echo "build"
$cc $flags "$here/vinelinkd.c" -o "$tmp/vinelinkd" -lpthread
$cc $flags -Wno-unused-function "$here/tests/test_vinelink.c" -o "$tmp/test_vinelink" -lpthread
$cc -std=c99 -O2 -Wall -Wextra -Werror -DVINELINK_HOST_UNIX -I"$here" -I"$link" -c "$here/vinelinkd.c" -o "$tmp/plain.o"

echo "unit tests"
"$tmp/test_vinelink"

cxx="${CXX:-g++}"
if command -v "$cxx" > /dev/null 2>&1; then
    echo "vinefb writer"
    $cxx -std=c++17 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined "$here/tests/test_writer.cpp" -o "$tmp/test_writer"
    "$tmp/test_writer" "$tmp"
else
    echo "no C++ compiler, skipping the vinefb writer test"
fi

echo "end to end"
python3 -I "$here/tests/e2e_phone.py" "$tmp/vinelinkd" "$tmp"
echo "vinelink tests passed"
