# Moppe on plain FTLC (x86-64 Linux)

`build.sh` compiles the entire desktop game's C++ and C sources in **one FTLC invocation**, then links one ELF object with the system compiler driver. This includes Box3D, Nanoarrow, Zstd and CORE-MATH. Vulkan function pointers work directly. No checked pointers or Vulkan bridge are involved.

Ninja supplies the source list and builds the shaders and snapshot header. The script expands CMake's unity lists back into separate source files so each translation unit keeps its own private names. This is a full rebuild, not an incremental object cache. The pinned project has 382 C++ and 78 C files.

## Build the compiler

Start at the root of this fork with an FTLC 0.5.9 release binary on PATH as `ftlc`. Use Bash and paths without spaces.

```bash
export EXAMPLE=$PWD/examples/moppe FTLC=$PWD/build/ftlc
mkdir -p build/gen
ftlc -std=c++23 -O3 src/tools/mkembed.cpp -o build/mkembed
build/mkembed src build/gen
ftlc -std=c++23 -O0 -Isrc -Ibuild/gen src/tools/mkimage.cpp -o build/mkimage
build/mkimage build/gen/libimage.bin build/gen/libimage_embed.cpp
ftlc -std=c++23 -O3 -Isrc -Ibuild/gen src/unity.cpp -o "$FTLC"
bash "$EXAMPLE/check.sh"
```

## Prepare the game

Use a separate work directory. Install CMake, Ninja, Clang 21, a system C compiler, SDL3 and Vulkan development libraries, Linux headers and a Vulkan driver. Moppe uses Nix to build its pinned `luv-shaderc` at configure time. The header directory below exposes just the third-party headers to FTLC, leaving its own C and C++ libraries in place.

```bash
git clone https://github.com/mbrock/moppe.git
git -C moppe checkout 99ec0aa09d7e9d5c1c268b97f0f078b99087604d
git -C moppe apply "$EXAMPLE/moppe.patch"
git clone https://github.com/mpusz/mp-units.git units
git -C units checkout f9016a280dcd62a040fa96df762241d6c8d9f633
git -C units apply "$EXAMPLE/mp-units.patch"
git clone --depth 1 -b v1.4.372 https://github.com/KhronosGroup/Vulkan-Headers.git vk
export HEADERS=$PWD/inc UNITS=$PWD/units
mkdir -p "$HEADERS"
ln -s /usr/include/{SDL3,linux,asm-generic,x86_64-linux-gnu/asm} "$PWD"/vk/include/{vulkan,vk_video} "$HEADERS/"
cd moppe
CC=clang CXX=clang++ cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DMOPPE_BUILD_DEVELOPER_TOOLS=OFF -DVulkan_INCLUDE_DIR="$PWD/../vk/include"
bash "$EXAMPLE/build.sh" build
```

Use upstream mp-units for the Clang reference (`ninja -C build -j8 moppe`). Only the FTLC invocation uses `UNITS`. The patches target these exact revisions. The units patch incorporates the [Filnix experiment](https://github.com/mbrock/filnix/tree/3a0d967f80d30249ca1624b6959aa1eb37d78c45) and adapts constrained point projections and conversions. It is a game-specific compatibility patch, not a general replacement for mp-units: it relaxes projection constraints and leaves out external conversion overloads.

## Native quantity algebra

With `UNITS` set to the patched library, run `bash "$EXAMPLE/check.sh"` again. It checks products, quotients, powers and cancellation against the library using `FTLC_VERIFY_MEMO=1`. Leave that flag off for timing.

The patch exposes the library's sorted numerator and denominator through `mp_units::detail::__ftl_mp_reduce`. FTLC combines positive integer powers, cancels identical factors, and instantiates the library's own dimension, unit or quantity specification. mp-units still orders the factors and decides which conversions and operations are legal. The alias has an ordinary C++ definition for older compilers, fractional powers and unsupported shapes. If you already have a patched checkout, apply the new patch to a fresh copy of the pinned upstream revision.

## Benchmark a full rebuild

From the prepared Moppe checkout, run `python3 "$EXAMPLE/benchmark.py" build`. The script uses the same `FTLC`, `HEADERS` and `UNITS` as `build.sh`. It disables FTLC's disk cache and verification instrumentation, discards one warmup, then reports three full builds and their column medians. `build` is compiler plus system link wall time, excluding Ninja preparation. Phase times cover only FTLC. Use `-j1` for a scaling control, or `--runs 5` for a longer sample.

Compare the base and candidate compilers on the same idle machine, using the same game tree and bootstrap compiler. Report the median `build` at `-j8` and the affected phase. Check the frame below separately, outside the timed runs.

## Run and compare

Run `build/moppe-ftlc` from the game checkout. For a repeatable offscreen comparison with Mesa lavapipe, adjust the ICD filename for your distribution:

```bash
export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json SDL_VIDEO_DRIVER=offscreen
export MOPPE_OPENING=none MOPPE_SCREENSHOT_FRAMES=1
for game in moppe moppe-ftlc; do
    time "build/$game" --world-size 2.5 --terrain-resolution 128 \
        --window-size 640x360 --screenshot "build/$game.png"
done
cmp build/moppe.png build/moppe-ftlc.png
```

Warm both caches before timing. This measures launch through screenshot and exit, not steady-state FPS. `--native-object` expects a complete program with `main`; keep callbacks and by-value structs within that compilation. It is not a general C++ ABI for interchanging arbitrary libraries.
