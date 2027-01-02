// MIT License, see LICENSE
#pragma once

// The shader backend selects a lane by offset, independent of spelling.
struct float2 { union { float x, r; }; union { float y, g; }; };
struct float3 {
    union { float x, r; }; union { float y, g; }; union { float z, b; };
};
struct float4 {
    union { float x, r; }; union { float y, g; };
    union { float z, b; }; union { float w, a; };
};
template<unsigned Binding> struct Texture2D {};
template<unsigned Binding> struct Sampler {};

template<unsigned T, unsigned S>
float4 gpu_sample(const Texture2D<T>&, const Sampler<S>&, const float2&);
float gpu_clamp(float, float, float);
float gpu_pow(float, float);
float gpu_fwidth(float);
float gpu_floor(float);

#define GPU_BINARY(V, OP)                         \
    V operator OP(const V&, const V&);            \
    V operator OP(const V&, float);               \
    V operator OP(float, const V&);
#define GPU_VECTOR(V)                             \
    GPU_BINARY(V, +)                              \
    GPU_BINARY(V, -)                              \
    GPU_BINARY(V, *)                              \
    GPU_BINARY(V, /)                              \
    V operator-(const V&);                        \
    float dot(const V&, const V&);                \
    float length(const V&);                       \
    V normalize(const V&);                        \
    V gpu_floor(const V&);                        \
    V gpu_fwidth(const V&);                       \
    V gpu_pow(const V&, float);                   \
    V gpu_pow(const V&, const V&);                \
    V gpu_clamp(const V&, float, float);          \
    V gpu_clamp(const V&, const V&, const V&);    \
    V mix(const V&, const V&, float);             \
    float2 swizzle(const V&, int, int);           \
    float3 swizzle(const V&, int, int, int);      \
    float4 swizzle(const V&, int, int, int, int);
GPU_VECTOR(float2)
GPU_VECTOR(float3)
GPU_VECTOR(float4)
#undef GPU_VECTOR
#undef GPU_BINARY

float3 cross(const float3&, const float3&);
float3 rgb(const float4&);
float4 rgba(const float3&, float);
