#pragma once
// Same operation on compilers without the experimental builtin.
consteval long long combine_powers(long long a, long long b, int sign) {
  long long result = 0;
  for (int i = 0; i < 56; i += 8) {
    int x = int((a >> i) & 255), y = int((b >> i) & 255);
    int power = (x >= 128 ? x-256 : x) + sign*(y >= 128 ? y-256 : y);
    if (power < -128 || power > 127) throw "exponent overflow";
    result |= (long long)(power & 255) << i;
  }
  return result;
}
#define __builtin_ftl_dimension combine_powers
