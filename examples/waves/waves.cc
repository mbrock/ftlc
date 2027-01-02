// MIT License, see LICENSE
#include "waves.hh"

// Moppe's sea_wave_scale: square the wave lane, then fade in over four metres.
BOTH float wave_scale(float amplitude, float depth) {
    float x = depth / 4.0f;
    float t = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    return amplitude * amplitude * t * t * (3.0f - 2.0f * t);
}

BOTH void advance(World* world, unsigned i) {
    if (i < world->count) {
        Sample* points = world->water.data->samples.data;
        float depth = points[i].depth + world->water.data->tide;
        float scale = wave_scale(points[i].amplitude, depth);
        points[i].scale = scale;
        float old = points[i].height;
        points[i].height = old + (scale - old) * world->blend;
    }
}
