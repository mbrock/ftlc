// MIT License, see LICENSE
#include "gpu.hh"

float saturate(float x) { return gpu_clamp(x, 0.0f, 1.0f); }
float mix(float a, float b, float t) { return a + (b - a) * t; }

// Two inks, warm paper, and a vermilion sun behind the ridge.
float4 tonemap_fragment(float2 uv, Texture2D<16> scene, Sampler<48> linear) {
    float4 c = gpu_sample(scene, linear, uv);
    float luma = 0.22f * c.r + 0.7f * c.g + 0.08f * c.b;
    float sky = saturate((c.b - c.g + 0.005f) * 36.0f);
    float dx = (uv.x - 0.685f) * 1.77778f;
    float dy = uv.y - 0.275f;
    float sun = sky * saturate((0.0144f - dx * dx - dy * dy) * 3200.0f);
    float edge = saturate(gpu_fwidth(luma) * 5.0f);
    float line = (uv.x * 1.77778f + uv.y) * 120.0f;
    float hatch = line - gpu_floor(line) < 0.23f ? 0.095f : 0.0f;
    float tone = saturate(luma * 1.22f - edge * 0.25f - hatch);
    float ink = gpu_floor(tone * 6.0f) / 6.0f;
    float light = saturate((ink - 0.32f) * 1.65f);
    float r = mix(0.036f + 0.09f * ink + 0.81f * light, 0.99f, sky);
    float g = mix(0.105f + 0.79f * ink, 0.80f + 0.35f * uv.y, sky);
    float b = mix(0.19f + 0.52f * ink, 0.56f + 0.48f * uv.y, sky);
    return {mix(r, 0.94f, sun), mix(g, 0.26f, sun), mix(b, 0.12f, sun), 1.0f};
}
