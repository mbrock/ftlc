# FTLC quantity experiment (Linux x86-64)

`<ftl/units.h>` implements a small typed subset for two Moppe workloads.
`__builtin_ftl_dimension` combines seven signed 8-bit powers at compile time,
rejecting overflow on each axis. The library separately tracks semantic kinds,
representations and point origins. It only defines selected operations and
conversions. It lacks general rational powers, arbitrary scales, the full
quantity registry and automatic fallback. Never mix objects across variants.

The river overlay replaces `terrain/domain.hh`. The vector overlay substitutes
a narrow `gfx/math.hh` and, in compact builds, four mp-units include paths.
It uses Moppe’s actual Vec2, Vec3, quaternion, matrix and finiteness code.
The river sources and the three test files are unchanged. The two overlays
are independent experiments, not a whole-game build.

## Run

Use a fresh work directory with `ftlc` (mbrock/ftlc perf/units-speed at 482d43e), `moppe`, `inc` and `units` as prepared by [the fork's Linux instructions](https://github.com/mbrock/ftlc/blob/482d43eabd62e5dade2cad5fd2ce2d0891b95b1f/examples/moppe/README.md), including both patches. Use its 0.5.9 bootstrap instructions and call the resulting compiler `ftlc/build/algebra`. The benchmark pins CPU 2. Adjust that in rbench.py if needed. Run from the work directory, which will also hold the probe binaries and diagnostics.

```bash
git clone -b experiment/ftl-units --depth 1 https://github.com/mbrock/ftlc native061
ln -s units algebra
pushd native061
# Place the upstream Linux 0.6.1 release binary here as ftlc-x64-linux.
mkdir -p build/gen
./ftlc-x64-linux -std=c++23 -O3 src/tools/mkembed.cpp -o build/mkembed
build/mkembed src build/gen
./ftlc-x64-linux -std=c++23 -O3 -Isrc -Ibuild/gen src/tools/mkimage.cpp -o build/mkimage
build/mkimage build/gen/libimage.bin build/gen/libimage_embed.cpp
./ftlc-x64-linux -std=c++23 -O3 -Isrc -Ibuild/gen src/unity.cpp -static -o build/stage1
popd
pushd moppe
ex=../native061/examples/units
source "$ex/aenv"
bash "$ex/rcheck"
python3 "$ex/rbench.py" "${flags[@]}"
python3 "$ex/powers.py"
```

## The compact types account for most of the savings

Median object compile times in one Linux orb, 31 randomized rounds after a
warmup, cache off, one CPU, including process startup. Each column times one
file. Compare the second and third rows to hold compiler and header scope
constant. The narrow math adapters differ where the two libraries differ.

| Compiler and variant | river.cc | units_test.cc |
|---|---:|---:|
| Fork with game headers (full / real) | 499 ms | 577 ms |
| Fork with narrow mp-units (mp / narrow) | 193 ms | 426 ms |
| Fork with portable compact library (small / compact) | 29 ms | 38 ms |
| 0.6.1 portable compact header (portable) | 32 ms | |
| 0.6.1 compact header with builtin (header) | 30 ms | |
| 0.6.1 embedded with builtin (image / vector) | 29 ms | 41 ms |

The last three river distributions overlap. `powers.py` stresses the builtin
separately with 512 distinct products and quotients checked against independently
computed types. Median syntax time over 15 runs was 18.6 ms with the builtin
and 23.6 ms with the equivalent consteval loop. This is a synthetic comparison.

`rbench.py` first compares 30,034 river floats byte for byte and runs the ten
units, matrix and quaternion tests in each vector configuration. `rcheck` also
tests motion, invalid expressions, type distinctions and exponent boundaries.
