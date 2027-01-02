# One edit changes both copies of the water

This experiment adds one compute entry point to the `--live` compiler at
`mbrock/ftlc` revision `3dc938cbfb884ab5df2da5cfdf8e82c891e9cb7a`.
Start with `waves.cc`. The smoothstep is a scalar adaptation of Moppe's
`sea_wave_scale`. The running height, synthetic water and test loop belong
to this example. The game and its unit types are not dependencies.

## Run it on x86-64 Linux

Use FTLC 0.5.9 as `ftlc` on PATH, SPIRV-Headers, SPIRV-Tools, Python 3.9+,
GNU binutils, a C and C++20 toolchain, Vulkan headers and loader, and a
Vulkan 1.2 device with buffer device address and coherent host-visible
memory. We used Mesa lavapipe. From the root of the patched checkout:

```sh
mkdir -p build/gen
ftlc -std=c++23 -O3 src/tools/mkembed.cpp -o build/mkembed
build/mkembed src build/gen
ftlc -std=c++23 -O3 -Isrc -Ibuild/gen src/tools/mkimage.cpp -o build/mkimage
build/mkimage build/gen/libimage.bin build/gen/libimage_embed.cpp
ln -s "${SPIRV_HEADERS:-/usr/include}/spirv" build/gen/spirv
ftlc -std=c++23 -Isrc -Ibuild/gen \
  -DFTLC_LIVE_GPU -O0 src/unity.cpp -o build/ftlc
export FTLC=$PWD/build/ftlc WAVE_OUTPUT=$PWD/build
python3 examples/waves/check.py
cmp build/wave0.spv build/wave5.spv
```

`SPIRV_HEADERS` points to the directory containing `spirv/unified1/spirv.hpp`.
Set `CXX` for a host compiler other than `g++`. Use a private build directory
and trusted inputs. This code runs native patches and unchecked device pointers.
Do not run the test with Python assertions disabled.

One compiler and one process stay alive. Each edit produces a fresh native
patch relative to the startup executable and a complete SPIR-V module. The
test validates the shader and links both into one numbered shared object.
The host prepares the native dispatch table, then creates the new pipeline.
Only after both succeed does it commit at a point with no calls or GPU work
in flight. This is a single-threaded test, not an atomic swap across workers.

At two metres the first sample's scale goes from 0.5 to 0.15625. Expect a
diagnostic about `double` (revision 2) and a deliberately missing shader
(revision 3). Both must leave revision 1 active. Revision 4 sets the scale to
1. Undo at revision 5 restores 0.5 but leaves a different running height.
Then the test replaces smoothstep with a linear ramp and times 20 different
gains. It checks the accumulated first sample independently, compares every
byte of 4,099 samples and checks all 61 spare lanes after every dispatch.

The reported interval begins before writing the file and includes validation,
packing, linking, loading, pipeline creation, execution and readback. Our
22.1 ms median used the Khronos validation layer and `MESA_SHADER_CACHE_DISABLE=true`.
The median compiler request alone took 3.1 ms. These are not game frame times.

## Try both Metal routes

After the Linux check, use SPIRV-Cross and SPIRV-Tools to produce both inputs:

```sh
for i in 0 1 4; do
  python3 examples/waves/air.py build/wave$i.spv > build/wave$i.ll
  spirv-cross build/wave$i.spv --msl --msl-version 30000 --output build/wave$i.metal
done
```

Take those six files and `examples/waves/metal.swift` to the same directory
on a Mac with Xcode 27.3 and its Metal toolchain. Run there:

```sh
for i in 0 1 4; do
  xcrun metal-as wave$i.ll -o wave$i.air
  xcrun -sdk macosx metallib wave$i.air -o wave$i.metallib
  xcrun -sdk macosx metal -std=metal3.0 -c wave$i.metal -o cross$i.air
  xcrun -sdk macosx metallib cross$i.air -o cross$i.metallib
done
swiftc metal.swift -o check
./check wave0.metallib:4 wave1.metallib:8 wave4.metallib:2 \
        cross0.metallib:4 cross1.metallib:8 cross4.metallib:2
```

Each dispatch starts fresh and compares to a Swift reference, with a 1e-6
absolute tolerance. The Apple Paravirtual device reported zero error for all
six. This checks execution, not live replacement on Metal. The AIR route
skips the Metal source compiler. It depends on a particular AIR version,
Apple's assembler and linker, and the driver. With the tools resolved once
and inputs already translated, median wall time over ten warm invocations
was 9.4 ms to assemble and link versus 19.4 ms to compile and link MSL.
This excludes translation, library loading and pipeline creation.

## Compare CUDA

Use the separate upstream `ftlc-cuda` 0.6.2 binary on Linux:

```sh
ftlc-cuda -ptx -arch=sm_90 examples/waves/cuda.cu -o build/waves.ptx
```

We inspected the PTX, not an NVIDIA dispatch. The two pointer loads, the
16-byte stride and fused operations are visible there. The live branch
predates CUDA. No CUDA compiler or runtime is needed for the Vulkan test.

## What this deliberately leaves open

`src/driver/live_gpu.cpp` reads the typed tree before native lowering. It
handles the example's plain records, unsigned indices, float expressions,
immutable locals, scalar stores, branches and nonrecursive helpers. It
recognizes `Gpu` by name and the host writes both device addresses by hand.
It has no general layout verifier, lifetime checks, resource reflection,
loops, textures, graphics stages or broad C++ diagnostics. `air.py` accepts
only this emitter's small dialect. Neither pass is safe for arbitrary input.
No claim of floating-point identity extends beyond the cases tested here.

A renderer needs to track the helpers each shader reads, prepare only affected
pipelines off the frame thread, reject incompatible layouts and retain old
resources until their fences signal. For WebGPU and portable HLSL, plan a
separate lowering to buffer bindings and offsets. SPIRV-Cross rejects this
physical addressing model for HLSL even at shader model 6.6.
