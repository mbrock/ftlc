// MIT License, see LICENSE
#include "gpu.hh"

struct PackedVertex { float4 position; float2 uv; float4 color; };

float channel(unsigned word, unsigned shift) {
    return float((word >> shift) & 255u) / 255.0f;
}

// Moppe's eleven-word HUD layout, here with positions already in clip space.
PackedVertex packed_vertex(unsigned vertex, unsigned instance,
                           Storage<unsigned, 1> vertices, Storage<float2, 2> offsets) {
    unsigned base = vertex * 11u;
    float x = gpu_as_float(gpu_load(vertices, base));
    float y = gpu_as_float(gpu_load(vertices, base + 1u));
    float z = gpu_as_float(gpu_load(vertices, base + 2u));
    float2 offset = gpu_load(offsets, instance);
    float2 uv = {gpu_as_float(gpu_load(vertices, base + 6u)),
                 gpu_as_float(gpu_load(vertices, base + 7u))};
    unsigned c = gpu_load(vertices, base + 8u);
    return {{x + offset.x, y + offset.y, z, 1.0f}, uv,
            {channel(c, 0u), channel(c, 8u), channel(c, 16u), channel(c, 24u)}};
}

float4 packed_fragment(float2 uv, float4 color, Storage<float4, 3> palette,
                       Storage<float, 4> gains) {
    // Select a tint by UV quadrant using the two sign bits.
    unsigned x = gpu_as_uint(uv.x) >> 31u;
    unsigned y = gpu_as_uint(uv.y) >> 31u;
    unsigned tint = x | (y << 1u);
    return color * gpu_load(palette, tint) * gpu_load(gains, (x ^ y) % 2u);
}
