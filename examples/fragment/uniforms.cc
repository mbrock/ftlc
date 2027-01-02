// MIT License, see LICENSE
#include "gpu.hh"

// build/ftlc --vertex=uniform_vertex --fragment=uniform_fragment examples/fragment/uniforms.cc -o build/uniforms
// Binding 0: offsets 0, 64, 80, 144; both matrices have a 16-byte column stride.
struct Frame { float4x4 projection; float4 tint; float4x4 view; float4 exposure; };
struct Mesh { float4x4 model; };
struct Vertex { float4 position; float4 color; };

// The local result is not a buffer layout. Its fields have different widths.
struct Projected { float3 xyz; float w; };
Projected project(const Uniform<Frame, 0>& frame, const float4& world) {
    float4x4 clip = frame.value.projection * frame.value.view;
    float4 p = clip * world;
    return {rgb(p), p.w};
}

float4 position(const Projected& p) {
    return rgba(p.xyz, p.w);
}

Vertex transform(const float4& p, const Uniform<Frame, 0>& frame, const Uniform<Mesh, 1>& mesh) {
    Projected point = project(frame, mesh.value.model * p);
    if (point.w < 0.0f) point = project(frame, p);
    return {position(point), frame.value.tint};
}

Vertex uniform_vertex(float4 p, Uniform<Frame, 0> frame, Uniform<Mesh, 1> mesh) {
    return transform(p, frame, mesh);
}

float4 uniform_fragment(float4 color, Uniform<Frame, 0> frame) {
    return color * frame.value.exposure.x;
}

// Pairing with this fragment must fail despite the identical 160-byte size.
struct WrongFrame { float4 tint; float4x4 projection, view; float4 exposure; };
float4 wrong_fragment(float4 color, Uniform<WrongFrame, 0> frame) {
    return color * frame.value.exposure.x;
}
