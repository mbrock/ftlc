// MIT License, see LICENSE
#include "gpu.hh"

float display(float hdr) {
    // Narkowicz's ACES fit and display gamma, as in the Moppe NHAL demo.
    float x = hdr * 0.8f;
    float y = x * (x * 2.51f + 0.03f) / (x * (x * 2.43f + 0.59f) + 0.14f);
    return gpu_pow(gpu_clamp(y, 0.0f, 1.0f), 0.4545454f);
}

float4 tonemap_fragment(float2 uv, Texture2D<16> scene, Sampler<48> linear) {
    float4 c = gpu_sample(scene, linear, uv);
    return {display(c.r), display(c.g), display(c.b), 1.0f};
}
