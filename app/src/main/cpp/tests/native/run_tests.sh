#!/bin/sh
# Builds the fake ROM, the engine, helper and link bridge tests on the host and runs them. Needs root, g++, python3, mke2fs, zlib.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
cpp="$here/../.."
out="${VINE_TEST_OUT:-/tmp/vine-native-tests}"
mkdir -p "$out"

g++ -std=c++17 -O2 -Wall -Wextra -static "$here/fake_init.cpp" -o "$out/fake_init"
g++ -std=c++17 -O2 -Wall -Wextra -static "$here/fake_tool.cpp" -o "$out/fake_tool"
python3 "$here/make_fixture.py" "$out/fixture" "$out/fake_init" "$out/fake_tool" > /dev/null

g++ -std=c++17 -O1 -g -Wall -Wextra -I"$cpp/tests/stubs" -I"$cpp/utils" \
    "$here/test_container.cpp" \
    "$cpp"/container/*.cpp "$cpp/utils/vine_utils.cpp" \
    -lz -o "$out/test_container"

g++ -std=c++17 -O1 -g -Wall -Wextra -I"$cpp/tests/stubs" -I"$cpp/utils" \
    "$cpp"/helper/*.cpp "$cpp"/container/*.cpp "$cpp"/diagnostics/host_probe.cpp "$cpp"/diagnostics/namespace_probe.cpp \
    "$cpp"/hv/*.cpp "$cpp/utils/vine_utils.cpp" -lz -lpthread -o "$out/vine_helper"

g++ -std=c++17 -O1 -g -Wall -Wextra -DVINE_TEST_VSOCK_AS_UNIX -I"$cpp/tests/stubs" -I"$cpp/utils" \
    "$cpp"/helper/*.cpp "$cpp"/container/*.cpp "$cpp"/diagnostics/host_probe.cpp "$cpp"/diagnostics/namespace_probe.cpp \
    "$cpp"/hv/*.cpp "$cpp/utils/vine_utils.cpp" -lz -lpthread -o "$out/vine_helper_hv"

g++ -std=c++17 -O1 -g -Wall -Wextra -I"$cpp/tests/stubs" -I"$cpp/utils" \
    "$here/test_units.cpp" "$cpp"/container/*.cpp "$cpp/utils/vine_utils.cpp" \
    -lz -o "$out/test_units"

# The display sources are compiled warning free here, and their tests run through run_display_tests.sh below
for src in display_bridge presenter software_presenter gles_presenter vulkan_presenter; do
    g++ -std=c++17 -O1 -Wall -Wextra -Wpedantic -Wshadow -Wno-unused-parameter -Werror -I"$cpp/tests/stubs" -I"$cpp/utils" \
        -c "$cpp/display/$src.cpp" -o "$out/$src.o"
done

g++ -std=c++17 -O1 -Wall -Wextra "$here/test_frame_limiter.cpp" -o "$out/test_frame_limiter"

gcc -std=gnu11 -O2 -g -Wall -Wextra -I"$cpp/link" "$here/test_vinelink_proto.c" -o "$out/test_vinelink_proto"
gcc -std=gnu11 -O2 -g -Wall -Wextra -I"$cpp/link" "$here/test_lz4_lite.c" -o "$out/test_lz4_lite"
g++ -std=c++17 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$cpp/tests/stubs" -I"$cpp/utils" \
    "$here/test_link_bridge.cpp" "$cpp/link/link_bridge.cpp" "$cpp/display/vinefb_reader.cpp" "$cpp/display/pixel_convert.cpp" \
    "$cpp/utils/vine_utils.cpp" -lpthread -o "$out/test_link_bridge"

gcc -std=gnu11 -O2 -Wall -Wextra -fPIC -shared -fvisibility=hidden "$cpp/shim/ashmem_shim.c" -o "$out/libvine_ashmem.so"
gcc -std=gnu11 -O1 -Wall -Wextra "$here/test_ashmem_shim.c" -L"$out" -lvine_ashmem -Wl,-rpath,"$out" -o "$out/test_ashmem_shim"
gcc -fPIC -shared "$here/fake_cutils.c" -o "$out/libfakecutils.so"
gcc -std=gnu11 "$here/test_ashmem_preload.c" -L"$out" -lfakecutils -Wl,-rpath,"$out" -o "$out/test_ashmem_preload"

"$out/test_frame_limiter"
"$out/test_vinelink_proto"
"$out/test_lz4_lite"
"$out/test_link_bridge"

VINE_TEST_OUT="$out/display" sh "$here/run_display_tests.sh"
VINE_TEST_STATIC="$out/fake_init" "$out/test_units"
"$out/test_ashmem_shim"
if "$out/test_ashmem_preload" > /dev/null; then echo "ashmem preload test must fail without the shim" >&2; exit 1; fi
LD_PRELOAD="$out/libvine_ashmem.so" "$out/test_ashmem_preload"
VINE_TEST_SHIM="$out/libvine_ashmem.so" "$out/test_container" "$out/fixture"
python3 "$here/test_helper.py" "$out/fixture" "$out/vine_helper"
chmod +x "$here/fake_crosvm.sh"
python3 "$here/test_hv.py" "$out/vine_helper_hv" "$here/fake_crosvm.sh"
