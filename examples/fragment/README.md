# Change the light without restarting the valley

`tonemap.cc` is the last pass of Moppe's NHAL demo, written in C++.
`print.cc` turns the same HDR scene into a woodcut. The terrain, 9,000
trees, shadows, animation, vertex shader and pipeline layout still come
from Moppe and Luv. Only the fragment program changes.

## Compile one pass

Build FTLC with `-DFTLC_LIVE_GPU` as in [the wave example](../waves/README.md).
From the FTLC root, with SPIRV-Tools and SPIRV-Cross on PATH:

```sh
export FTLC=$PWD/build/ftlc
for name in tonemap print; do
  "$FTLC" --fragment=tonemap_fragment examples/fragment/$name.cc -o build/$name.spv
  spirv-val --target-env vulkan1.2 build/$name.spv
done
spirv-cross build/tonemap.spv --reflect
```

The entry takes a `float2` at location zero, followed by `Texture2D<N>`
and `Sampler<N>` arguments, and returns a `float4` at location zero. `N`
is the Vulkan binding in set zero. The example uses 16 and 48 because
that's how Luv maps NHAL's texture zero and sampler zero. These numbers
are in the example, not the compiler. No device address feature is needed.

This is a small subset. Use the records and intrinsics in `gpu.hh`, scalar
helpers, initialized locals, arithmetic, comparisons and `?:`. Keep samples
and derivatives outside divergent branches. There is no uniformity analysis,
general vector algebra, loop lowering, vertex stage or arbitrary C++ ABI.
The compiler reads FTLC's checked tree, including the hidden return slot
and temporaries FTLC already introduced for C++ records. It emits SPIR-V
directly, without invoking another shader compiler.

## Make an edit on Linux

Use a disposable checkout of `mbrock/moppe` at
`94d82e0e2131721df3b2e706a879c3b4936a976a`. Set `MOPPE` to its absolute
path and configure its usual Linux build in its Nix shell. The optional
patch adds a command pipe to `nhal-demo`, not the game. Apply it once:

```sh
git -C "$MOPPE" apply "$PWD/examples/fragment/nhal.patch"
cmake --build "$MOPPE/build" --target nhal-demo
demo=$MOPPE/build/nhal-demo
shaders=$MOPPE/build/nhal-shaders
python3 examples/fragment/live.py "$demo" "$shaders" --check build/frames
cp examples/fragment/tonemap.cc build/edit.cc
python3 examples/fragment/live.py "$demo" "$shaders" --watch build/edit.cc
```

While flying, change `0.8f` in `build/edit.cc`, or copy `print.cc` over
it. Try a typo and then undo. The watcher polls every 20 ms. FTLC's
`--edit` process retains the parsed include prefix; a changed prefix falls
back to a cold compile. The watcher validates the candidate, compares its
reflected interface with Luv's original and atomically renames the file
before requesting a swap. NHAL builds the replacement between frames and
retires the old handle through its existing Vulkan fences. Pipeline creation
is still synchronous. Use only trusted shader inputs.

`--check` needs no display. It freezes time and uses native MSAA to avoid
temporal jitter. It compares the Luv and FTLC frames byte for byte, changes
to the print, deliberately breaks C++ and then moves the texture to slot 17.
Each rejection must leave the print intact. Undo must recover the first
frame. The expected C++ diagnostic is part of the test. Exact equality was
observed on lavapipe; floating-point contraction may differ on other GPUs.
The printed swap time ends at pipeline installation, before drawing and
readback. It excludes polling and waiting for a previous frame to finish
in this stepped mode.

## Check the other targets

```sh
spirv-cross "$shaders/tonemap.fragment.spv" --msl --msl-version 30000 --output build/luv.metal
spirv-cross build/tonemap.spv --msl --msl-version 30000 --output build/t.metal
spirv-cross build/print.spv --msl --msl-version 30000 --output build/print.metal
for name in tonemap print; do
  spirv-cross build/$name.spv --hlsl --shader-model 60 --output build/$name.hlsl
  dxc -T ps_6_0 -E main build/$name.hlsl -Fo build/$name.dxil
  naga build/$name.spv build/$name.wgsl
  naga build/$name.wgsl
done
```

On a Mac, put the three `.metal` files and `metal.swift` in one directory.
Run `swiftc metal.swift -o check && ./check` there. It draws a synthetic
HDR pattern with each shader, checks the tonemap against Luv and a CPU
reference and checks that the print changes the image. This route uses
Apple's runtime MSL compiler. The DXIL and WGSL checks above do not run
the shaders or remap bindings for Moppe's other backends.
