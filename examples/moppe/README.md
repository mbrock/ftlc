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

## Use the native units replacement

Run `dev.py` in an **unpatched** Moppe checkout (tested at `6398d75c8a59b53c46d37da9b6c144cc38a4f66d`) with the usual Linux dependencies, CMake, Ninja and Python 3.9 or newer. Leave `UNITS` unset. The driver expands the Ninja graph and applies six unrelated FTLC language workarounds to private copies under `build/ftlc-linux`. It builds the offline game without the optional login service.

The driver finds SDL3, Vulkan and Linux headers through `cc` and links just those directories into the build tree. If they are not on the compiler's include path, set `HEADERS` to a directory containing the links as shown under the older `build.sh` workflow below. Do not put all of `/usr/include` on FTLC's search path.

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
unset UNITS
python3 "$EXAMPLE/dev.py" build -j8 --time=json
build/ftlc-linux/moppe-ftlc
python3 "$EXAMPLE/dev.py" build --tests -j8
build/ftlc-linux/moppe-tests-ftlc
python3 "$EXAMPLE/dev.py" build --world -j8
set -o pipefail
script -qec 'build/ftlc-linux/moppe-world-ftlc 257 play 123 2>build/ftlc-linux/world.log' /dev/null \
  | tr -d '\r' | diff -u tests/terrain/world-fingerprint-257.txt -
```

The pseudo-terminal keeps the last lines of stdout visible with the native-object runtime. For a timing control, set `UNITS` to the **patched** checkout prepared below, run the same `dev.py` command with `FTLC_NOCACHE=1` and compare the `compile` and `parse` times with `UNITS` unset. Use the same compiler, flags and source tree. `compile` excludes Ninja and the system link.

For ordinary development, `python3 "$EXAMPLE/dev.py" build -j8 --cache` replays an unchanged native ELF object and reuses machine code for unchanged functions after an edit. The system link still runs. Omit `--time` and `--time=json` and unset `FTLC_NOCACHE` to enable caching. Set `FTLC_CACHE_VERIFY=1` to regenerate hits and compare them on a changed build.

`include/mp-units/` forwards the game's existing includes to `ftl/units.h`. The compiler combines ten signed six-bit exponents in a checked constant expression. Half steps represent hydraulic square roots. A quantity holds just its representation. C++ types carry scale, named kinds, axes and origins; the game keeps its own `QUANTITY_SPEC` registry. No plugin, type erasure, generated game header or runtime unit table is needed.

This replaces the library for **Moppe**, not arbitrary mp-units projects. It covers the units, dimensions, motion equations, vector protocols, formatting and casts used here. It does not implement the full ISQ, arbitrary fractional exponents, rounding policies, external quantity adapters or general origin conversions. Compiler-private spellings of anonymous specs can differ, so use separate development caches. Continue to check new quantity code with upstream mp-units. To compare conversion rules, result types, point arithmetic and floating-point rounding with the unmodified version fetched by CMake:

```bash
out=build/ftlc-linux
flags=(-std=c++23 -DNDEBUG -ffp-contract=off -I.)
clang++ "${flags[@]}" -O1 -Ibuild/_deps/mp-units-src/src/{core,systems,utility}/include \
    "$EXAMPLE/compat.cc" -o "$out/upstream"
"$FTLC" "${flags[@]}" -O3 -I"$EXAMPLE/include" "$EXAMPLE/compat.cc" -o "$out/native"
"$out/upstream" > "$out/upstream.txt" && "$out/native" > "$out/native.txt"
diff -u "$out/upstream.txt" "$out/native.txt"
```

## Keep an edit session open

From the Moppe checkout, pick the C++ file you are changing:

```bash
python3 "$EXAMPLE/dev.py" build --edit moppe/game/game_step.cc -j8
```

The terminal checks the file on save. Type `build` to relink the game, `check` to repeat a check, or `quit` to release the checkpoints. A check sees the file and its own headers; only a build checks the whole program and refreshes generated inputs. The first check and first build each pay for parsing once. The build keeps several GB resident. The driver defaults to `-O0` in edit mode; pass `-O3` for an optimized game. Put `--tests` or `--world` before `--edit` to work on those targets. The file must belong to that target and cannot be one of the six files patched during preparation.

For scripts, pipe one command per line. The reported build total includes Ninja, FTLC, and the system link. `--time=json` reports compiler phases in a worker after the fork, excluding checkpoint creation and dependency validation.

```bash
printf 'check\ncheck\nbuild\nbuild\nquit\n' | \
  python3 "$EXAMPLE/dev.py" build --edit moppe/game/game_step.cc -j8 --time=json
```

FTLC's `--edit` on Linux and macOS reads the final input, a C++ source, again on each request. It holds the parsed prefix just after that file's includes, including the active macros, and forks a private worker for each replacement. A failed compile leaves the parent intact. For builds the driver puts that file last and passes `--c-first` so the checkpoint includes the C libraries. To compare output byte for byte, keep that order and flag in the clean compile too. Without `--c-first`, FTLC groups C++ before C as usual.

Other inputs, the include prologue, new library requirements, directives the worker cannot resolve, or an edit that outgrows the reserved space can invalidate the checkpoint. The driver falls back to an ordinary compile. Use a new session to change focus or flags. Sessions do not use the on-disk build cache.

The first successful build also gives the parent a private pack of unlinked machine code. Later workers reuse matching functions, including their constant tables, and resolve all addresses again against the current program. They always compare against that first build. `FTLC_CACHE_VERIFY=1` regenerates the hits and checks the bytes and relocations; leave it off when measuring. Both `-O0` and `-O3` use this path. Outside a session, `--cache` can reuse optimized functions on Apple Silicon as well as x86-64 Linux.

For a direct client, pass `--edit` with `-fsyntax-only` for checks. For builds use `--edit --native-object` on x86-64 Linux or `--edit` alone on Apple Silicon, which writes a signed Mach-O executable directly. Wait for `ready`, send `check` or `build` followed by a newline, and read `result N` on stdout. Diagnostics use stderr. Status 3 (also possible before `ready`) means retry without `--edit`. `quit` or EOF closes the session. Run `FTLC=$PWD/build/ftlc python3 examples/moppe/check_edit.py "$(mktemp -d)"` to exercise the protocol on either host.

## Prepare the older patched-library build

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
