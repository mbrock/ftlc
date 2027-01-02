# Change the light without restarting the valley

`tonemap.cc` draws the final fullscreen triangle of Moppe's NHAL demo.
FTLC compiles both shaders from one C++ file. In `print.cc` the vertex
shader adds a paper color at each corner. The rasterizer interpolates it
and the fragment shader uses it for the sky. You can make that change
while the valley is running. This directory contains the original isolated
test. For the entire valley and individual game passes, use Moppe's
`experiment/ftlc-shaders` branch and `tools/ftlc/shaders.py` instead of
applying the demo patch below.

## Compile one pass

Build FTLC with `-DFTLC_LIVE_GPU` as in [the wave example](../waves/README.md).
From the FTLC root, with SPIRV-Tools and SPIRV-Cross on PATH:

```sh
export FTLC=$PWD/build/ftlc
for name in tonemap print; do
  "$FTLC" --vertex=tonemap_vertex --fragment=tonemap_fragment examples/fragment/$name.cc -o build/$name
done
"$FTLC" --vertex=mesh_vertex --fragment=mesh_fragment examples/fragment/attributes.cc -o build/attributes
for name in tonemap print attributes; do
  spirv-val --target-env vulkan1.2 build/$name.vertex.spv
  spirv-val --target-env vulkan1.2 build/$name.fragment.spv
done
spirv-cross build/print.vertex.spv --reflect
```

With both flags FTLC parses once and checks the stages agree before writing
either module. With only one flag `-o` names the exact output file.

By default FTLC marks shader arithmetic `NoContraction`. Pass
`-ffp-contract=fast` to let the driver fuse operations, as in Luv's SPIR-V.
This changes rounding and can move the edge of a triangle. It does not
change native code or the wave example's device-address kernel.

* The first two `unsigned` vertex inputs read `VertexIndex` and `InstanceIndex`. Each
  `float`, `float2`, `float3` or `float4` parameter reads a vertex attribute
  starting at location zero. `attributes.cc` shows a mesh input layout.
* Return a `float4` clip position, or a record with that position first.
  Subsequent fields become smooth varyings unless wrapped in `Flat<T>`.
  The fragment matches their order, widths and interpolation. It may omit
  trailing varyings. Read `FragCoord`, `FrontFacing` and `Flat<T>` via
  `.value`. Return a `float4` or one field per attachment (`scene_copy.cc`).
  A depth-only fragment can return `void` and call `gpu_discard_if` to
  cut holes in a shadow (`cutout.cc`).
* `Texture2D<N>`, `Depth2D<N>` and `Sampler<N>` are resources at binding
  `N` in set zero. Use explicit levels outside fragments. NHAL's first
  texture and sampler use 16 and 48.
* `Uniform<Frame, N>` checks the C++ offsets of contiguous `float4` and
  column-major `float4x4` members. Read `frame.value.projection` as in
  `uniforms.cc`. Take the block by value at the entry point and pass it
  to helpers by `const Uniform<Frame, N>&`. Each field still loads directly
  from the same descriptor. `Storage<T, N>` is a read-only runtime array of `unsigned`,
  `uint4`, `float`, `float2` or `float4`. `packed.cc` pulls vertices from raw words.

`gpu.hh` declares the C++ overloads. FTLC emits SPIR-V vector instructions
directly from the checked tree. Use `xyzw` or `rgba` component names,
`swizzle(v, 2, 1, 0)` for constant permutations, and `+`, `-`, `*`, `/`
with vectors of equal width or a scalar on either side. Helpers can return
vectors or plain records of scalars, vectors and matrices. Initialize every
field, assign whole records and pass them on by const reference. These
records need no std140 padding and never become stage inputs or bindings.
Pass textures, samplers and storage buffers by value to forward their
bindings. A `void` helper can write through a buffer, as `copy_word` does
in `groups.cc`. Let it fall through at the end of the function.
The header also declares dot, cross, length, normalize, mix, clamp,
power, floor and fragment derivatives.

Use initialized locals, whole-vector assignments, scalar compounds,
`if/else`, short-circuit conditions and counted `for` loops (`loop.cc`).
Use unsigned indices. There are no early returns, component writes,
arbitrary pointers, bounds checks or uniformity checks. Keep derivatives,
implicit samples and barriers out of divergent control flow.

## Compute with descriptors

```sh
"$FTLC" --compute=reduce examples/fragment/groups.cc -o build/groups.spv
python3 examples/fragment/check.py
```

Unlike the [wave kernel](../waves/README.md), this entry needs no device
addresses or host runtime. `Invocation<X, Y, Z>` sets the workgroup size,
with Y and Z defaulting to one. `Invocation<8, 8>` and `Invocation<64>`
both launch 64 lanes. The tag supplies global `x`, `y`, `z` and the local
linear index `local`. Check the target device's per-axis and total limits.
`RWStorage<T, N>` permits reads and writes, and `gpu_atomic_add` on unsigned
elements returns the old value (device scope, relaxed ordering). A
`Shared<T, Count>` parameter allocates a workgroup array, not a binding.
`gpu_barrier()` synchronizes the group and makes shared writes visible.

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

While flying, change `p * 0.5f` to `p * float2{-0.5f, 0.5f}` to mirror
the scene. Copy `print.cc` over the file to replace both stages. Try a
typo and then undo. The watcher polls every 20 ms. FTLC's
`--edit` process retains the parsed include prefix; a changed prefix falls
back to a cold compile. The watcher validates both modules. The varyings
may change together, but vertex inputs, resources and color outputs must
still match the original pass. NHAL reads both files on command, builds
one pipeline between frames and retires the old handle through its Vulkan
fences. Pipeline creation is synchronous. Use only trusted shader inputs.

`--check` needs no display. It freezes time and uses native MSAA to avoid
temporal jitter. It compares the Luv and FTLC frames byte for byte, checks
the mirror to within one channel level and switches to the print. A typo,
an invalid swizzle, a vertex derivative, mismatched varyings and a moved
texture binding must each leave the print intact. Undo must recover the
first frame. The diagnostics are part of the test. Exact equality was
observed on lavapipe; floating-point contraction may differ on other GPUs.
The printed swap time ends at pipeline installation, before drawing and
readback. It excludes polling and waiting for a previous frame to finish
in this stepped mode.

## Check the other targets

```sh
for stage in vertex fragment; do
  if [ "$stage" = vertex ]; then profile=vs_6_0; flip=--flip-vert-y
  else profile=ps_6_0; flip=; fi
  spirv-cross "$shaders/tonemap.$stage.spv" --msl --msl-version 30000 $flip --output build/luv.$stage.metal
  for name in tonemap print attributes; do
    path=build/$name.$stage
    spirv-cross $path.spv --msl --msl-version 30000 $flip --output $path.metal
    spirv-cross $path.spv --hlsl --shader-model 60 --output $path.hlsl
    dxc -T $profile -E main $path.hlsl -Fo $path.dxil
    naga $path.spv $path.wgsl
    naga $path.wgsl
  done
done
```

On a Mac, put the eight `.metal` files and `metal.swift` in one directory.
Run `swiftc metal.swift -o check && ./check` there. It draws a synthetic
HDR pattern, checks the tonemap against Luv and a CPU reference and checks
that the print changes the image. It also draws an interleaved vertex buffer
and checks the interpolated result at every pixel. This route uses
Apple's runtime MSL compiler. The DXIL and WGSL checks above do not run
the shaders or remap bindings for Moppe's other backends.
