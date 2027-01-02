// MIT License, see LICENSE
#include "gpu.hh"

// Report the sum of each 64-lane group and count the groups that saw light.
void reduce(Invocation<64> lane, Storage<float, 0> samples, RWStorage<float, 1> sums,
            RWStorage<unsigned, 2> count, Shared<float, 64> tile) {
    gpu_store(tile, lane.local, gpu_load(samples, lane.x));
    gpu_barrier();
    if (lane.local == 0u) {
        float total = 0.0f;
        for (unsigned i = 0u; i < 64u; ++i) total += gpu_load(tile, i);
        gpu_store(sums, lane.x / 64u, total);
        if (total > 0.0f) gpu_atomic_add(count, 0u, 1u);
    }
}

void copy_word(Storage<uint4, 0> src, RWStorage<uint4, 1> dst, unsigned i) {
    gpu_store(dst, i, gpu_load(src, i));
}

// Copy a 256-wide image without interpreting its packed words as floats.
void copy_tile(Invocation<16, 4> lane, Storage<uint4, 0> src, RWStorage<uint4, 1> dst) {
    unsigned i = lane.y * 256u + lane.x;
    copy_word(src, dst, i);
}
