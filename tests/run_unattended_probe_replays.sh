#!/bin/sh
set -eu

tests=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
source_dir=${MAA_CORE_SOURCE:-${tests%/tests}}
libraries=${MAA_DEBUG_LIB_DIR:-"$source_dir/build/bin/Debug"}
deps=${MAA_OPENCV_PREFIX:-"$source_dir/src/MaaUtils/MaaDeps/vcpkg/installed/maa-arm64-osx"}
resources=${MAA_RESOURCE_DIR:-"$source_dir"}
kr="$resources/resource/global/YoStarKR"
scratch=$(mktemp -d)
echo "Native replay logs: $scratch"

compile() {
    "${CXX:-c++}" -std=gnu++20 -DASST_DEBUG -DASST_WITH_EMULATOR_EXTRAS=0 -fno-access-control \
        -I"$source_dir/include" -I"$source_dir/src/MaaCore" -I"$source_dir/src/MaaUtils/include" \
        -I"$source_dir/3rdparty/include" -isystem "$deps/include" -isystem "$deps/include/opencv4" \
        "$tests/$1.cpp" -L"$libraries" -L"$deps/lib" -Wl,-rpath,"$libraries" -Wl,-rpath,"$deps/lib" \
        -lMaaCore -lopencv_world4 -o "$scratch/$1"
}

if [ "$#" -lt 3 ] || [ $(( $# % 3 )) -ne 0 ]; then
    echo "Usage: $0 PROBE matched|blocked|unknown FRAME_PNG [PROBE EXPECTATION FRAME_PNG ...]" >&2
    exit 2
fi
compile unattended_probe_replay
if "$scratch/unattended_probe_replay" "$scratch" "$resources" "$kr" Synthetic matched "$tests/unattended_text.png" "$@" > "$scratch/output.log" 2>&1; then
    grep '^PROBE ' "$scratch/output.log"
else
    tail -30 "$scratch/output.log" >&2
    exit 1
fi
