# FTLC river experiment (Linux x86-64)

This tests one scalar subset, not a replacement for mp-units. Do not link objects from the different variants together. The overlay substitutes the terrain domain include. River source and public header stay unchanged.

Use a fresh work directory with `ftlc` (mbrock/ftlc perf/units-speed at 482d43e), `moppe`, `inc` and `units` as prepared by [the fork's Linux instructions](https://github.com/mbrock/ftlc/blob/482d43eabd62e5dade2cad5fd2ce2d0891b95b1f/examples/moppe/README.md), including both patches. Use its 0.5.9 bootstrap instructions and call the resulting compiler `ftlc/build/algebra`. The benchmark pins CPU 2. Adjust that in rbench.py if needed. Run from the work directory, which will also hold the probe binaries and diagnostics.

```bash
git clone -b experiment/ftl-units --depth 1 https://github.com/mbrock/ftlc native061
ln -s units algebra
cp -R native061/examples/units/{aenv,rcheck,rtypes.cc,rprobe.cc,rbench.py,overlay} .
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
source ../aenv
bash ../rcheck
python3 ../rbench.py "${flags[@]}"
```

After one warmup per mode, 31 randomized rounds gave median object times of 468 ms (full), 188 (mp), 26 (small), 28 (header), 27 (image). The first three use the fork, the last two the rebuilt 0.6.1. Includes process startup. The probe compares 30,034 float results byte for byte with the first variant. The subset omits most representations, operations, quantity specifications, conversions, points and vectors. It does not implement automatic fallback.
