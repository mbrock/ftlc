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
struct uint4 { unsigned x, y, z, w; };
struct FragCoord { float4 value; };
struct FrontFacing { bool value; };
template<class T> struct Flat { T value; };
struct float4x4 { float4 c0, c1, c2, c3; }; // columns
float4 operator*(const float4x4&, const float4&);
float4x4 operator*(const float4x4&, const float4x4&);
template<class T, unsigned Binding> struct Uniform { T value; };
template<unsigned Binding> struct Texture2D {};
template<unsigned Binding> struct Depth2D {};
template<unsigned Binding> struct Sampler {};

template<unsigned T> float4 gpu_texel(const Texture2D<T>&, const float2&);
template<unsigned T> float gpu_texel(const Depth2D<T>&, const float2&);
template<unsigned T, unsigned S>
float4 gpu_sample(const Texture2D<T>&, const Sampler<S>&, const float2&);
template<unsigned T, unsigned S>
float4 gpu_sample_level(const Texture2D<T>&, const Sampler<S>&, const float2&, float);
template<unsigned T, unsigned S>
float gpu_sample_level(const Depth2D<T>&, const Sampler<S>&, const float2&, float);
template<unsigned T, unsigned S>
float gpu_compare(const Depth2D<T>&, const Sampler<S>&, const float2&, float);
float gpu_clamp(float, float, float);
float gpu_pow(float, float);
float gpu_fwidth(float);
float gpu_ddx(float);
float gpu_ddy(float);
void gpu_discard_if(bool);
float gpu_floor(float);
float gpu_min(float, float);
float gpu_max(float, float);
float gpu_abs(float);
float gpu_sqrt(float);
float gpu_sin(float);
float gpu_cos(float);
float gpu_exp(float);
float gpu_exp2(float);
float gpu_log2(float);
float gpu_fract(float);
float gpu_smoothstep(float, float, float);
float mix(float, float, float);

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
    V gpu_ddx(const V&);                          \
    V gpu_ddy(const V&);                          \
    V gpu_pow(const V&, float);                   \
    V gpu_pow(const V&, const V&);                \
    V gpu_clamp(const V&, float, float);          \
    V gpu_clamp(const V&, const V&, const V&);    \
    V gpu_min(const V&, const V&);                \
    V gpu_min(const V&, float);                   \
    V gpu_min(float, const V&);                   \
    V gpu_max(const V&, const V&);                \
    V gpu_max(const V&, float);                   \
    V gpu_max(float, const V&);                   \
    V gpu_abs(const V&);                          \
    V gpu_sqrt(const V&);                         \
    V gpu_sin(const V&);                          \
    V gpu_cos(const V&);                          \
    V gpu_exp(const V&);                          \
    V gpu_exp2(const V&);                         \
    V gpu_log2(const V&);                         \
    V gpu_fract(const V&);                        \
    V gpu_smoothstep(float, float, const V&);     \
    V gpu_smoothstep(const V&, const V&, const V&); \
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

// Read-only set-zero buffers of unsigned, uint4, float, float2 or float4.
template<class T, unsigned Binding> struct Storage {};
template<class T, unsigned Binding>
T gpu_load(Storage<T, Binding>, unsigned index);
float gpu_as_float(unsigned);
unsigned gpu_as_uint(float);

// x/y/z are global. local is the linear lane index within the workgroup.
template<unsigned X, unsigned Y = 1, unsigned Z = 1> struct Invocation { unsigned x, y, z, local; };
template<class T, unsigned Binding> struct RWStorage {};
template<class T, unsigned Count> struct Shared {};
template<class T, unsigned B> T gpu_load(RWStorage<T, B>, unsigned);
template<class T, unsigned B> void gpu_store(RWStorage<T, B>, unsigned, T);
template<unsigned B> unsigned gpu_atomic_add(RWStorage<unsigned, B>, unsigned, unsigned);
template<class T, unsigned N> T gpu_load(Shared<T, N>, unsigned);
template<class T, unsigned N> void gpu_store(Shared<T, N>, unsigned, T);
void gpu_barrier();
float gpu_log(float);
