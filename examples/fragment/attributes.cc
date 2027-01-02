// MIT License, see LICENSE
#include "gpu.hh"

// The Metal test feeds three interleaved attributes, with different values
// per lane so a swapped input, swizzle or arithmetic operand is visible.
struct Vertex { float4 position; float3 tangent; float4 color; };

Vertex mesh_vertex(float2 p, float3 normal, float4 color) {
    float3 tangent = cross(normalize(normal), float3{0.0f, 0.0f, 1.0f});
    return {{p.x, p.y, 0.0f, 1.0f}, tangent, color};
}

float4 mesh_fragment(float3 tangent, float4 color) {
    float3 gain = 2.0f - 1.0f / float3{2.0f, 4.0f, 8.0f};
    float3 c = gain * swizzle(color, 2, 0, 1) + tangent;
    return {c.r, c.y, c.b, color.w};
}
