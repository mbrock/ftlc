// MIT License, see LICENSE
#include "gpu.hh"

// build/ftlc --vertex=uniform_vertex --fragment=uniform_fragment examples/fragment/uniforms.cc -o build/uniforms
// Binding 0: offsets 0, 64, 80, 144; both matrices have a 16-byte column stride.
struct Frame { float4x4 projection; float4 tint; float4x4 view; float4 exposure; };
struct Mesh { float4x4 model; };
struct Vertex { float4 position; float4 color; };

Vertex uniform_vertex(float4 p, Uniform<Frame, 0> frame, Uniform<Mesh, 1> mesh) {
    float4x4 clip = frame.value.projection * frame.value.view;
    return {clip * (mesh.value.model * p), frame.value.tint};
}

float4 uniform_fragment(float4 color, Uniform<Frame, 0> frame) {
    return color * frame.value.exposure.x;
}

// Pairing with this fragment must fail despite the identical 160-byte size.
struct WrongFrame { float4 tint; float4x4 projection, view; float4 exposure; };
float4 wrong_fragment(float4 color, Uniform<WrongFrame, 0> frame) {
    return color * frame.value.exposure.x;
}
