#!/bin/sh
# Display reader, guest writer, presenter policy and bridge tests, no root needed so they can run in CI. Needs g++.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
cpp="$here/../.."
out="${VINE_TEST_OUT:-$(mktemp -d)}"
mkdir -p "$out"

g++ -std=c++17 -O2 -g -Wall -Wextra -I"$cpp/tests/stubs" -I"$cpp/utils" \
    "$here/test_display.cpp" "$cpp/display/pixel_convert.cpp" "$cpp/display/vinefb_reader.cpp" -lpthread -o "$out/test_display"

g++ -std=c++17 -O2 -g -Wall -Wextra -I"$cpp/tests/stubs" -I"$cpp/utils" -I"$cpp/../../../../rom/hwc" \
    "$here/test_vinefb_writer.cpp" "$cpp/display/pixel_convert.cpp" "$cpp/display/vinefb_reader.cpp" -lpthread -o "$out/test_vinefb_writer"

g++ -std=c++17 -O2 -g -Wall -Wextra -I"$cpp/tests/stubs" -I"$cpp/utils" \
    "$here/test_presenter_policy.cpp" -o "$out/test_presenter_policy"

# The bridge links the real presenters. EGL, GLES and Vulkan are stubbed, so only the software path can attach on the host
g++ -std=c++17 -O2 -g -Wall -Wextra -I"$cpp/tests/stubs" -I"$cpp/utils" \
    "$here/test_display_bridge.cpp" "$cpp/display/display_bridge.cpp" "$cpp/display/presenter.cpp" \
    "$cpp/display/software_presenter.cpp" "$cpp/display/gles_presenter.cpp" "$cpp/display/vulkan_presenter.cpp" \
    "$cpp/display/pixel_convert.cpp" "$cpp/display/vinefb_reader.cpp" -lpthread -ldl -o "$out/test_display_bridge"

"$out/test_display"
"$out/test_vinefb_writer"
"$out/test_presenter_policy"
VINE_TEST_QUIET=1 "$out/test_display_bridge"
