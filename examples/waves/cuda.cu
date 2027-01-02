// MIT License, see LICENSE
#include <cuda_runtime.h>
#include "waves.cc"

__global__ void step(World* world) {
    advance(world, blockIdx.x * blockDim.x + threadIdx.x);
}
