// MIT License, see LICENSE
#pragma once

#ifdef __CUDACC__
#define BOTH __host__ __device__
#else
#define BOTH
#endif

// A T* in the CPU mirror. The Vulkan uploader writes the corresponding
// device address into the same eight bytes in a separate device record.
template<class T> struct Gpu { T* data; };

struct Sample {
    float depth, amplitude, scale, height;
};
struct Water {
    Gpu<Sample> samples;
    float tide;
};
struct World {
    unsigned count;
    Gpu<Water> water;
    float blend;
};
static_assert(sizeof(Sample) == 16 && sizeof(Water) == 16 && sizeof(World) == 24);
