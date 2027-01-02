// MIT License, see LICENSE
#include "gpu.hh"

struct Screen { float4 position; float2 uv; };

Screen loop_vertex(unsigned index) {
    float2 p = {-1.0f, 1.0f};
    if (index == 1u) p = p + float2{4.0f, 0.0f};
    else if (index == 2u) p = p - float2{0.0f, 4.0f};
    return {{p.x, p.y, 0.0f, 1.0f}, p * 0.5f};
}

// Blend four ripples with alternating warm and cool highlights.
float4 loop_fragment(float2 uv) {
    float3 color = {0.0f, 0.0f, 0.0f};
    float weight = 0.0f;
    for (unsigned i = 0u; i < 4u; ++i) {
        float angle = float(i) * 1.5707963f;
        float2 center = float2{gpu_cos(angle), gpu_sin(angle)} * 0.18f;
        float r = length(uv - center);
        float ring = gpu_abs(gpu_fract(r * 6.0f) - 0.5f);
        float w = gpu_exp(-r) * mix(1.0f, 0.1f, gpu_smoothstep(0.0f, 0.3f, ring));
        if (i == 0u || i == 2u)
            color = color + float3{1.0f, 0.6f, 0.3f} * w;
        else
            color = color + float3{0.2f, 0.6f, 1.0f} * w;
        weight += w;
    }
    return rgba(gpu_sqrt(color / gpu_max(weight, 0.001f)), 1.0f);
}
