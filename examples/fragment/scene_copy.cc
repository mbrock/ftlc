// MIT License, see LICENSE
#include "gpu.hh"

// Moppe core/post.lisp: present-vertex and scene-copy-fragment.
struct Screen { float4 position; float2 uv; };
struct SceneCopy { float4 color; float4 depth; };

Screen scene_copy_vertex(unsigned vertex_index) {
    float index = float(vertex_index);
    float2 corner = {index == 1.0f ? 3.0f : -1.0f, index == 2.0f ? 3.0f : -1.0f};
    return {{corner.x, -1.0f * corner.y, 0.0f, 1.0f},
            {corner.x * 0.5f + 0.5f, 0.5f - corner.y * 0.5f}};
}

float read_depth(Depth2D<17> depth, const float2& at) {
    return gpu_texel(depth, at);
}

SceneCopy scene_copy_fragment(float2 uv, FragCoord pixel,
                              Texture2D<16> scene, Depth2D<17> scene_depth) {
    float2 at = gpu_floor(swizzle(pixel.value, 0, 1));
    float z = read_depth(scene_depth, at);
    return {gpu_texel(scene, at), {z, 0.0f, 0.0f, 1.0f}};
}
