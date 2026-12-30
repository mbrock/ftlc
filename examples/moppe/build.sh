#!/usr/bin/env bash
# Run in the patched moppe checkout. CMake owns the source list and shaders.
set -euo pipefail
: "${FTLC:?path to the compiler}" "${UNITS:?patched mp-units checkout}" "${HEADERS:?directory containing SDL3 and Vulkan headers}"
build=$(realpath "${1:-build}")
ninja -C "$build" moppe-snapshot-build moppe_nhal_world_spirv moppe_nhal_orogeny_spirv
ninja -C "$build" -t commands moppe > "$build/moppe.commands"
sources=()
while IFS= read -r file; do
    case "$file" in
        */Unity/*.cxx)
            # Pass the original files so private names stay local to each unit.
            mapfile -t -O "${#sources[@]}" sources < <(sed -n 's/^#include "\(.*\)"/\1/p' "$file") ;;
        *) sources+=("$file") ;;
    esac
done < <(awk '/ -c .*\.(cc|cxx|cpp|c)$/ {print $NF}' "$build/moppe.commands")
echo "Compiling ${#sources[@]} sources in one invocation"
time "$FTLC" "${@:2}" --native-object -std=c++23 -O3 -ffp-contract=off -DNDEBUG \
    -DBOX3D_DOUBLE_PRECISION -DNANOARROW_IPC_WITH_ZSTD -DCORE_MATH_IGNORE_FLAGS \
    -DNXT_RT_ENABLE_TRACE=0 -DMOPPE_SOURCE_DIR=\"$PWD\" -DMOPPE_GPU_EVOLUTION \
    -I. -I"$HEADERS" -Inxt/src -Ithird_party/{box3d/src,box3d/include,nanoarrow,zstd} \
    -I"$UNITS"/src/{core,systems,utility}/include -I"$build"/{capture,nhal-orogeny,nhal-world,site-shaders} \
    "${sources[@]}" -o "$build/moppe-ftlc.o"
time cc "$build/moppe-ftlc.o" -lSDL3 -lvulkan -lm -pthread -o "$build/moppe-ftlc"
