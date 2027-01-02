// MIT License, see LICENSE
#include "gpu.hh"

struct Print { float4 position; float2 uv; float3 paper; };

Print tonemap_vertex(unsigned index) {
    float2 p = {index == 1u ? 3.0f : -1.0f, index == 2u ? -3.0f : 1.0f};
    float2 uv = p * 0.5f + 0.5f;
    // Let the rasterizer interpolate the paper gradient across the triangle.
    float3 paper = float3{0.99f, 0.68f, 0.43f} + uv.y * float3{0.0f, 0.72f, 0.78f};
    return {{p.x, p.y, 0.0f, 1.0f}, uv, paper};
}

float saturate(float x) { return gpu_clamp(x, 0.0f, 1.0f); }

// Two inks, warm paper, and a vermilion sun behind the ridge.
float4 tonemap_fragment(float2 uv, float3 paper, Texture2D<16> scene, Sampler<48> linear) {
    float4 c = gpu_sample(scene, linear, uv);
    float luma = dot(swizzle(c, 0, 1, 2), float3{0.22f, 0.7f, 0.08f});
    float sky = saturate((c.b - c.g + 0.005f) * 36.0f);
    float2 d = (uv - float2{0.685f, 0.275f}) * float2{1.77778f, 1.0f};
    float sun = sky * saturate((0.12f - length(d)) * 720.0f);
    float edge = saturate(gpu_fwidth(luma) * 5.0f);
    float line = (uv.x * 1.77778f + uv.y) * 120.0f;
    float hatch = line - gpu_floor(line) < 0.23f ? 0.095f : 0.0f;
    float tone = saturate(luma * 1.22f - edge * 0.25f - hatch);
    float ink = gpu_floor(tone * 6.0f) / 6.0f;
    float light = saturate((ink - 0.32f) * 1.65f);
    float3 forest = {0.036f + 0.09f * ink + 0.81f * light, 0.105f + 0.79f * ink, 0.19f + 0.52f * ink};
    return rgba(mix(mix(forest, paper, sky), float3{0.94f, 0.26f, 0.12f}, sun), 1.0f);
}
