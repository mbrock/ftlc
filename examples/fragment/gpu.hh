// MIT License, see LICENSE
#pragma once

struct float2 { float x, y; };
struct float4 { float r, g, b, a; };
template<unsigned Binding> struct Texture2D {};
template<unsigned Binding> struct Sampler {};

template<unsigned T, unsigned S>
float4 gpu_sample(const Texture2D<T>&, const Sampler<S>&, const float2&);
float gpu_clamp(float, float, float);
float gpu_pow(float, float);
float gpu_fwidth(float);
float gpu_floor(float);
