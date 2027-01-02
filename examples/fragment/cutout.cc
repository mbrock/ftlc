// MIT License, see LICENSE
#include "gpu.hh"

struct Cutout { float4 position; Flat<float> lift; Flat<float3> normal; };

Cutout cutout_vertex(float4 p, float lift, float3 n) {
    return {p, {lift}, {n}};
}

void cutout_fragment(Flat<float> lift, Flat<float3> normal, FrontFacing face) {
    gpu_discard_if(lift.value < 0.004f || (face.value && normal.value.y < 0.0f));
}

void smooth_fragment(float lift) {
    gpu_discard_if(lift < 0.004f);
}
