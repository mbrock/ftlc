#pragma once
#include <mp-units/framework.h>
namespace mp_units::utility {
template <class T, int N> struct cartesian_vector {
  static_assert(N == 3);
  using value_type = T;
  static constexpr std::integral_constant<std::size_t, N> extent{};
  T v[N]{};
  constexpr cartesian_vector() = default;
  constexpr cartesian_vector(T x, T y, T z) : v{x, y, z} {}
  constexpr T &operator[](std::size_t i) { return v[i]; }
  constexpr const T &operator[](std::size_t i) const { return v[i]; }
  constexpr bool operator==(const cartesian_vector &) const = default;
  constexpr cartesian_vector operator-() const { return {-v[0], -v[1], -v[2]}; }
  constexpr cartesian_vector operator+(const cartesian_vector &b) const {
    return {v[0] + b[0], v[1] + b[1], v[2] + b[2]};
  }
  constexpr cartesian_vector operator-(const cartesian_vector &b) const { return *this + -b; }
  constexpr cartesian_vector &operator+=(const cartesian_vector &b) { return *this = *this + b; }
  constexpr cartesian_vector &operator-=(const cartesian_vector &b) { return *this = *this - b; }
  template <detail::RealScalar S> constexpr auto operator*(S x) const {
    return cartesian_vector<decltype(v[0] * x), N>{v[0] * x, v[1] * x, v[2] * x};
  }
  template <detail::RealScalar S> friend constexpr auto operator*(S x, const cartesian_vector &v) {
    return v * x;
  }
  template <detail::RealScalar S> constexpr auto operator/(S x) const {
    return cartesian_vector<decltype(v[0] / x), N>{v[0] / x, v[1] / x, v[2] / x};
  }
  constexpr auto magnitude() const {
    using std::hypot;
    return hypot(v[0], v[1], v[2]);
  }
  constexpr auto unit() const { return *this / magnitude(); }
  friend constexpr auto scalar_product(const cartesian_vector &a, const cartesian_vector &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  }
  friend constexpr cartesian_vector vector_product(const cartesian_vector &a, const cartesian_vector &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
  }
};
} // namespace mp_units::utility
