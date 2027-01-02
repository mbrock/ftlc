#pragma once
#include <cmath>
#include <concepts>
#include <cstddef>
#include <limits>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace mp_units {
namespace detail {
// The game needs half-powers of length for hydraulic geometry. Store each
// power in half steps. Keep angles and the two screen spaces independent.
using dim_t = long long;
inline constexpr dim_t length = 2, time = 2LL << 6, mass = 2LL << 12, temperature = 2LL << 18,
                       angle = 2LL << 24, display = 2LL << 30, raster = 2LL << 36, occurrence = 2LL << 42,
                       cardinality = 2LL << 48, storage = 2LL << 54;
constexpr int exponent(dim_t d, int shift) { return (((d >> shift) & 63) ^ 32) - 32; }
template <std::size_t N> struct symbol {
  char data[N];
  constexpr symbol(const char (&s)[N]) {
    for (std::size_t i = 0; i < N; ++i)
      data[i] = s[i];
  }
};
constexpr long long gcd(long long a, long long b) {
  while (b) {
    auto r = a % b;
    a = b;
    b = r;
  }
  return a;
}
template <dim_t D> struct dimension_tag {
  static constexpr dim_t dim = D;
};
template <class T> consteval std::string_view type_name() {
  constexpr std::string_view pretty = __PRETTY_FUNCTION__;
  constexpr auto start = pretty.find("T = ") + 4;
  constexpr auto end = pretty.find(';', start);
  return pretty.substr(start, (end == std::string_view::npos ? pretty.size() - 1 : end) - start);
}
struct zero {
  template <class T>
    requires std::is_arithmetic_v<T>
  consteval zero(T x) {
    if (x != 0)
      throw "expected zero";
  }
};
} // namespace detail
template <detail::dim_t D, long long N = 1, long long B = 1, int P = 0> struct unit {
  static constexpr detail::dim_t dim = D;
  static constexpr long long num = N, den = B;
  static constexpr int pi = P;
  using unit_tag = void;
};
namespace detail {
using mp_units::unit;
template <class U> using canonical = unit<U::dim, U::num, U::den, U::pi>;
// Carry named factors through products so that px/pt * pt is exactly px,
// including in calls that use template argument deduction (e.g. std::min).
template <class Base, class A, class B> struct tagged : Base {
  using first = A;
  using second = B;
};
template <class U> consteval auto factor() {
  if constexpr (requires { typename U::named_tag; })
    return U{};
  else if constexpr (requires { typename U::first; })
    return typename U::first{};
  else
    return unit<0>{};
}
template <class U, class V, class Result> consteval auto resolve_name() {
  using A = decltype(factor<U>());
  using B = decltype(factor<V>());
  if constexpr (__is_same(Result, canonical<A>))
    return A{};
  else if constexpr (__is_same(Result, canonical<B>))
    return B{};
  else if constexpr (requires { typename U::second; }) {
    using C = typename U::second;
    if constexpr (__is_same(Result, canonical<C>))
      return C{};
    else if constexpr (__is_same(A, B))
      return Result{};
    else
      return tagged<Result, A, C>{};
  } else if constexpr (requires { typename V::second; })
    return resolve_name<V, U, Result>();
  else if constexpr (__is_same(A, unit<0>))
    return tagged<Result, B, A>{};
  else if constexpr (__is_same(A, B))
    return Result{};
  else
    return tagged<Result, A, B>{};
}
template <class U, class V, int Sign> consteval auto combine() {
  constexpr auto d = __builtin_ftl_dimension(U::dim, V::dim, Sign);
  constexpr auto n = Sign == 1 ? V::num : V::den;
  constexpr auto b = Sign == 1 ? V::den : V::num;
  constexpr auto g1 = gcd(U::num, b), g2 = gcd(U::den, n);
  using result = unit<d, (U::num / g1) * (n / g2), (U::den / g2) * (b / g1), U::pi + Sign * V::pi>;
  if constexpr (__is_same(U, canonical<U>) && __is_same(V, canonical<V>))
    return result{};
  else
    return resolve_name<U, V, result>();
}
} // namespace detail
template <class T>
concept Unit = requires { typename T::unit_tag; };
template <Unit A, Unit B> constexpr auto operator*(A, B) { return detail::combine<A, B, 1>(); }
template <Unit A, Unit B> constexpr auto operator/(A, B) { return detail::combine<A, B, -1>(); }
template <Unit A, Unit B> constexpr bool operator==(A, B) {
  return __is_same(detail::canonical<A>, detail::canonical<B>);
}
template <int N, int B = 1, Unit U> constexpr auto pow(U u) {
  static_assert(N >= 0 && B > 0);
  if constexpr (N == 0)
    return detail::unit<0>{};
  else if constexpr (B == 1 && N == 1)
    return u;
  else if constexpr (B == 1)
    return u * pow<N - 1>(u);
  else {
    static_assert(U::num == 1 && U::den == 1 && U::pi == 0);
    constexpr auto d = [] {
      long long result = 0;
      for (int shift = 0; shift < 60; shift += 6) {
        int power = detail::exponent(U::dim, shift) * N;
        if (power % B || power / B < -32 || power / B > 31)
          throw "unsupported power";
        result |= static_cast<long long>((power / B) & 63) << shift;
      }
      return result;
    }();
    return detail::unit<d>{};
  }
}
inline constexpr detail::unit<0> one{};
inline constexpr detail::unit<0, 1, 100> percent{};
template <long long N, long long B> inline constexpr detail::unit<0, N, B> mag_ratio{};
namespace si {
inline constexpr detail::unit<detail::length> metre{};
inline constexpr detail::unit<detail::time> second{};
inline constexpr detail::unit<detail::mass> kilogram{};
inline constexpr detail::unit<detail::temperature> kelvin{};
inline constexpr struct degree_Celsius_t : detail::unit<detail::temperature> {
} degree_Celsius;
inline constexpr detail::unit<detail::angle> radian{};
inline constexpr detail::unit<detail::angle, 1, 180, 1> degree{};
inline constexpr auto steradian = radian * radian;
inline constexpr detail::unit<detail::time, 60> minute{};
inline constexpr detail::unit<detail::time, 3600> hour{};
inline constexpr auto hertz = one / second;
inline constexpr auto newton = kilogram * metre / second / second;
inline constexpr auto pascal = newton / metre / metre;
inline constexpr auto joule = newton * metre;
inline constexpr auto watt = joule / second;
template <auto U> inline constexpr auto kilo = U * mag_ratio<1000, 1>;
template <auto U> inline constexpr auto centi = U * mag_ratio<1, 100>;
template <auto U> inline constexpr auto milli = U * mag_ratio<1, 1000>;
template <auto U> inline constexpr auto micro = U * mag_ratio<1, 1000000>;
namespace unit_symbols {
inline constexpr auto m = metre;
inline constexpr auto s = second;
inline constexpr auto m2 = m * m;
inline constexpr auto s2 = s * s;
inline constexpr auto mm = milli<metre>;
inline constexpr auto km = kilo<metre>;
inline constexpr auto h = hour;
inline constexpr auto Hz = hertz;
inline constexpr auto kg = kilogram;
inline constexpr auto W = watt;
inline constexpr auto kW = kilo<watt>;
inline constexpr auto N = newton;
inline constexpr auto J = joule;
inline constexpr auto rad = radian;
inline constexpr auto deg = degree;
inline constexpr auto K = kelvin;
} // namespace unit_symbols
} // namespace si
namespace non_si {
using si::hour;
using si::minute;
inline constexpr detail::unit<detail::time, 86400> day{};
} // namespace non_si
enum class quantity_tensor_order { scalar, vector };
struct subkind_t {};
struct non_negative_t {};
inline constexpr subkind_t subkind{};
inline constexpr non_negative_t non_negative{};
template <auto Spec, auto U> struct reference {
  using reference_tag = void;
  static constexpr auto spec = Spec;
  static constexpr auto unit = U;
  static constexpr auto dim = U.dim;
};
template <class T>
concept Specified = requires { typename T::reference_tag; };
template <class T>
concept Reference = Unit<T> || Specified<T>;
template <class T>
concept QuantitySpec = requires { typename T::spec_tag; };
template <QuantitySpec A, QuantitySpec B> constexpr bool operator==(A, B) { return __is_same(A, B); }
namespace detail {
template <class S, class D, bool Cast> consteval bool can_specify();
}
template <detail::dim_t D> struct spec_base {
  using spec_tag = void;
  using parent = void;
  static constexpr bool sub = false;
  static constexpr bool restricted = false;
  static constexpr detail::dim_t dim = D;
  template <class Self, Unit U>
    requires(U::dim == D)
  constexpr auto operator[](this Self, U) {
    return reference<Self{}, U{}>{};
  }
  template <class Self, class Q>
    requires(Q::unit.dim == D &&
             detail::can_specify<std::remove_cv_t<decltype(Q::quantity_spec)>, Self, false>())
  constexpr auto operator()(this Self, const Q &q) {
    return q.v * Self{}[Q::unit];
  }
  template <class Self, class T>
    requires(D == 0 && std::is_arithmetic_v<T>)
  constexpr auto operator()(this Self, T x) {
    return x * Self{}[one];
  }
};
namespace detail {
using mp_units::spec_base;
template <dim_t D> struct anonymous_spec : spec_base<D> {};
template <class A, class B, int Sign>
struct combined_spec : spec_base<__builtin_ftl_dimension(A::dim, B::dim, Sign)> {
  using lhs = A;
  using rhs = B;
  static constexpr int sign = Sign;
  static constexpr bool restricted = A::restricted || B::restricted;
};
} // namespace detail
template <QuantitySpec A, QuantitySpec B> constexpr auto operator/(A, B) {
  return detail::combined_spec<A, B, -1>{};
}
template <auto Parent, auto... Properties> struct quantity_spec : detail::spec_base<Parent.dim> {
  using parent = std::remove_cv_t<decltype(Parent)>;
  static constexpr bool sub = (__is_same(decltype(Properties), subkind_t) || ...);
  static constexpr bool restricted = sub || parent::restricted;
};
template <detail::symbol Name> struct base_dimension {
  static constexpr std::string_view text = Name.data;
  static_assert(text == "P" || text == "Px" || text == "#" || text == "@");
  static constexpr auto dim = text == "#"    ? detail::occurrence
                              : text == "@"  ? detail::cardinality
                              : text == "Px" ? detail::raster
                                             : detail::display;
  static constexpr bool restricted = false;
  using parent = void;
  static constexpr bool sub = false;
};
template <auto Spec> struct kind_unit : detail::unit<Spec.dim> {
  static constexpr auto kind = Spec;
};
template <auto Spec> inline constexpr kind_unit<Spec> kind_of{};
template <detail::symbol Name, auto Definition> struct named_unit : detail::canonical<decltype(Definition)> {
  using named_tag = void;
  static constexpr auto symbol = Name;
  static constexpr auto definition = Definition;
};
inline constexpr struct dimensionless final : detail::spec_base<0> {
} dimensionless;
namespace isq {
#define FTL_SPEC(NAME, UNIT)                                                                                 \
  inline constexpr struct NAME final : detail::spec_base<(UNIT).dim> {                                       \
  } NAME
FTL_SPEC(length, si::metre);
inline constexpr struct height final : quantity_spec<length> {
} height;
inline constexpr struct width final : quantity_spec<length> {
} width;
inline constexpr struct displacement final : quantity_spec<length> {
} displacement;
inline constexpr struct position_vector final : quantity_spec<displacement> {
} position_vector;
FTL_SPEC(area, si::metre *si::metre);
FTL_SPEC(volume, si::metre *si::metre *si::metre);
FTL_SPEC(duration, si::second);
FTL_SPEC(time, si::second);
FTL_SPEC(speed, si::metre / si::second);
FTL_SPEC(velocity, si::metre / si::second);
FTL_SPEC(acceleration, si::metre / si::second / si::second);
FTL_SPEC(angular_measure, si::radian);
FTL_SPEC(angular_velocity, si::radian / si::second);
FTL_SPEC(angular_acceleration, si::radian / si::second / si::second);
FTL_SPEC(pressure, si::pascal);
FTL_SPEC(mass, si::kilogram);
FTL_SPEC(power, si::watt);
FTL_SPEC(force, si::newton);
FTL_SPEC(impulse, si::newton *si::second);
FTL_SPEC(moment_of_force, si::newton *si::metre);
FTL_SPEC(attenuation, one / si::metre);
#undef FTL_SPEC
#define FTL_RATIO(NAME)                                                                                      \
  inline constexpr struct NAME final : quantity_spec<dimensionless> {                                        \
  } NAME
FTL_RATIO(static_friction_coefficient);
FTL_RATIO(kinetic_friction_factor);
FTL_RATIO(rolling_resistance_factor);
FTL_RATIO(drag_coefficient);
FTL_RATIO(mechanical_efficiency);
FTL_RATIO(rotation);
FTL_RATIO(refractive_index);
FTL_RATIO(relative_mass_density);
#undef FTL_RATIO
} // namespace isq
namespace angular {
inline constexpr auto angle = isq::angular_measure;
using si::radian;
} // namespace angular
template <auto Spec> struct component_vectors {};
template <auto X, auto Z> struct vector_axes {
  static constexpr auto x = X;
  static constexpr auto z = Z;
};
namespace detail {
template <class T> consteval auto unit_of() {
  if constexpr (Unit<T>)
    return T{};
  else
    return T::unit;
}
template <class T> consteval auto spec_of() {
  if constexpr (Unit<T>)
    return anonymous_spec<T::dim>{};
  else
    return T::spec;
}
constexpr dim_t physical(dim_t d) { return d & ~(63LL << 24); }
template <class T> consteval auto family() {
  if constexpr (T::sub || __is_same(typename T::parent, void))
    return T{};
  else
    return family<typename T::parent>();
}
template <class S, class T> consteval bool derives() {
  if constexpr (__is_same(S, T))
    return true;
  else if constexpr (requires { typename S::parent; } && !__is_same(typename S::parent, void))
    return derives<typename S::parent, T>();
  else
    return false;
}
// Equations such as displacement / duration name a velocity. Integrating a
// velocity yields a displacement too, but the converse conversion is explicit.
template <auto Named, bool Definition> struct equation : quantity_spec<Named> {
  static constexpr bool definition = Definition;
};
template <class S, class T> consteval bool implies() {
  if constexpr (derives<S, T>())
    return true;
  else if constexpr (requires { T::definition; })
    return T::definition && derives<S, typename T::parent>();
  else
    return false;
}
template <class S, class D, bool Cast> consteval bool can_specify() {
  if constexpr (__is_same(S, D) || __is_same(S, anonymous_spec<S::dim>) ||
                __is_same(D, anonymous_spec<D::dim>))
    return true;
  else if constexpr (requires { typename S::lhs; } || requires { typename D::lhs; })
    return true;
  else if constexpr (derives<S, D>() || derives<D, S>())
    return true;
  else if constexpr (Cast)
    return !S::restricted || !D::restricted || __is_same(decltype(family<S>()), decltype(family<D>()));
  else
    return false;
}
template <class A, class B> consteval bool compatible() {
  if constexpr (__is_same(A, B))
    return true;
  else if constexpr (physical(A::dim) != physical(B::dim))
    return false;
  else if constexpr (Unit<A> && Unit<B>)
    return true;
  else if constexpr (Unit<A>)
    return A::dim == B::dim || A::dim == physical(A::dim);
  else if constexpr (Unit<B>)
    return A::dim == B::dim || B::dim == physical(B::dim);
  else {
    using S = decltype(spec_of<A>());
    using T = decltype(spec_of<B>());
    if constexpr (requires { S::definition; } || requires { T::definition; })
      return implies<S, T>() || implies<T, S>();
    else
      return __is_same(decltype(family<S>()), decltype(family<T>()));
  }
}
template <class F, class T> consteval bool implicit() {
  if constexpr (Unit<F>)
    return F::dim == T::dim || F::dim == physical(F::dim);
  else if constexpr (Unit<T>)
    return F::dim == T::dim && !F::spec.restricted;
  else
    return compatible<F, T>() && implies<decltype(spec_of<F>()), decltype(spec_of<T>())>();
}
template <class F, class T> consteval bool constructible() {
  using S = decltype(spec_of<F>());
  using D = decltype(spec_of<T>());
  if constexpr (__is_same(F, T))
    return true;
  else if constexpr (physical(F::dim) != physical(T::dim))
    return false;
  else if constexpr (__is_same(S, struct dimensionless) || __is_same(D, struct dimensionless))
    return true;
  else if constexpr (Unit<F> || Unit<T>)
    return compatible<F, T>();
  else if constexpr (F::dim == 0 && T::dim == 0)
    return true;
  else if constexpr (F::dim != T::dim)
    return false;
  else if constexpr (requires { typename S::lhs; })
    return !D::restricted || __is_same(typename S::lhs, D) || (S::sign == 1 && __is_same(typename S::rhs, D));
  else if constexpr (requires { S::definition; })
    return !D::restricted;
  else if constexpr (requires { typename D::lhs; } || requires { D::definition; })
    return !S::restricted;
  else
    return derives<S, D>() || derives<D, S>();
}
template <class S, auto U> consteval auto rebind() {
  if constexpr (__is_same(S, anonymous_spec<S::dim>))
    return U;
  else
    return reference<S{}, U>{};
}
template <class R> consteval bool natural_unit() {
  if constexpr (Unit<R>)
    return true;
  else if constexpr (requires { R::unit.definition.kind; })
    return R::unit.definition.kind == R::spec;
  else
    return false;
}
template <class A, class B, int Sign> consteval auto compose() {
  using U = decltype(unit_of<A>());
  using V = decltype(unit_of<B>());
  constexpr auto result = combine<U, V, Sign>();
  using L = decltype(spec_of<A>());
  using R = decltype(spec_of<B>());
  if constexpr (natural_unit<A>() && natural_unit<B>())
    return result;
  else if constexpr (Sign == -1 && __is_same(A, B))
    return dimensionless[result];
  else if constexpr (__is_same(B, unit<0>))
    return A{};
  else if constexpr (Sign == 1 && __is_same(A, unit<0>))
    return B{};
  else if constexpr (B::dim == 0 && !R::restricted)
    return rebind<L, result>();
  else if constexpr (Sign == 1 && A::dim == 0 && !L::restricted)
    return rebind<R, result>();
  else if constexpr (Sign == -1 && Unit<B> && A::dim == B::dim && !L::restricted)
    return result;
  else if constexpr (Sign == 1 && Unit<A> && !Unit<B>)
    return compose<B, A, Sign>();
  else if constexpr (Unit<B> && !L::restricted && derives<L, struct isq::displacement>() &&
                     result.dim == isq::velocity.dim)
    return equation<isq::velocity, true>{}[result];
  else if constexpr (Unit<B> && !L::restricted &&
                     (derives<L, struct isq::velocity>() || derives<L, struct isq::displacement>()) &&
                     result.dim == isq::acceleration.dim)
    return equation<isq::acceleration, true>{}[result];
  else if constexpr (Unit<B> && derives<L, struct isq::velocity>() && result.dim == isq::displacement.dim)
    return equation<isq::displacement, false>{}[result];
  else if constexpr (Unit<B> && derives<L, struct isq::acceleration>() && result.dim == isq::velocity.dim)
    return equation<isq::velocity, false>{}[result];
  else if constexpr (Sign == 1 && requires { typename R::lhs; }) {
    if constexpr (R::sign == -1 && __is_same(typename R::rhs, L))
      return rebind<typename R::lhs, result>();
    else
      return reference<combined_spec<L, R, Sign>{}, result>{};
  } else if constexpr (requires { typename L::lhs; }) {
    if constexpr (Sign == -L::sign && __is_same(typename L::rhs, R))
      return rebind<typename L::lhs, result>();
    else if constexpr (Sign == -1 && L::sign == 1 && __is_same(typename L::lhs, R))
      return rebind<typename L::rhs, result>();
    else
      return reference<combined_spec<L, R, Sign>{}, result>{};
  } else
    return reference<combined_spec<L, R, Sign>{}, result>{};
}
// A sum never depends on operand order. Use the largest shared integral
// subdivision, e.g. one kilometre plus one metre gives 1001 metres.
template <class A, class B> consteval auto common_unit() {
  if constexpr (__is_same(A, B))
    return A{};
  else if constexpr (A::dim != B::dim) {
    if constexpr (A::dim == physical(A::dim))
      return B{};
    else
      return A{};
  } else {
    using U = unit<A::dim, gcd(A::num, B::num), A::den / gcd(A::den, B::den) * B::den,
                   (A::pi < B::pi ? A::pi : B::pi)>;
    if constexpr (__is_same(U, canonical<A>))
      return A{};
    else if constexpr (__is_same(U, canonical<B>))
      return B{};
    else
      return U{};
  }
}
template <class A, class B> consteval auto common_spec() {
  if constexpr (derives<B, A>())
    return A{};
  else if constexpr (derives<A, B>())
    return B{};
  else if constexpr (implies<B, A>())
    return A{};
  else if constexpr (implies<A, B>())
    return B{};
  else
    return common_spec<typename A::parent, B>();
}
template <class A, class B> consteval auto common_reference() {
  if constexpr (__is_same(A, B))
    return A{};
  else {
    constexpr auto u = common_unit<decltype(unit_of<A>()), decltype(unit_of<B>())>();
    if constexpr (Unit<A> && Unit<B>)
      return u;
    else if constexpr (Unit<A>)
      return B::spec[u];
    else if constexpr (Unit<B>)
      return A::spec[u];
    else
      return common_spec<decltype(spec_of<A>()), decltype(spec_of<B>())>()[u];
  }
}
template <class F, class T, class R, class To = R> consteval bool scalable() {
  if constexpr (!std::is_integral_v<To>)
    return true;
  else if constexpr (std::is_floating_point_v<R>)
    return false;
  else if constexpr (__is_same(canonical<F>, canonical<T>))
    return true;
  else
    return F::pi == T::pi && combine<F, T, -1>().den == 1;
}
template <class F, class T, class To = void, class R> constexpr auto convert(R value) {
  if constexpr (__is_same(canonical<F>, canonical<T>))
    return value;
  else if constexpr (std::is_integral_v<R> && std::is_floating_point_v<To>)
    return convert<F, T>(To(value));
  else {
    constexpr auto ratio = combine<F, T, -1>();
    constexpr auto pi = 3.14159265358979323846264338327950288;
    static_assert(ratio.pi >= -1 && ratio.pi <= 1);
    constexpr double factor = double(ratio.num) / double(ratio.den) *
                              (ratio.pi == 1    ? pi
                               : ratio.pi == -1 ? 1.0 / pi
                                                : 1.0);
    // Round the multiplier to the element type first, as mp-units does.
    // A pure divisor uses one division, never a pre-rounded reciprocal.
    if constexpr (std::is_integral_v<R>)
      return R(value * ratio.num / ratio.den);
    else if constexpr (std::is_floating_point_v<R>) {
      if constexpr (ratio.num == 1 && ratio.pi == 0)
        return value / R(ratio.den);
      else
        return value * R(factor);
    } else {
      using element = typename R::value_type;
      if constexpr (ratio.num == 1 && ratio.pi == 0)
        return value / element(ratio.den);
      else
        return value * element(factor);
    }
  }
}
template <class R>
concept Vector = requires(const R &r) {
  r[0];
  r.magnitude();
};
template <class R>
concept RealScalar = std::is_arithmetic_v<R> || requires(const R &r) { r.balance(); };
} // namespace detail
template <Reference R> constexpr auto get_unit(R) { return detail::unit_of<R>(); }
template <class R> inline constexpr bool treat_as_floating_point = std::is_floating_point_v<R>;
template <class R>
  requires requires { typename R::value_type; }
inline constexpr bool treat_as_floating_point<R> = std::is_floating_point_v<typename R::value_type>;
template <class R, quantity_tensor_order O>
concept RepresentationOf = (O == quantity_tensor_order::vector ? detail::Vector<R> : detail::RealScalar<R>);
template <Reference A, Reference B>
  requires(Specified<A> || Specified<B>)
constexpr auto operator*(A, B) {
  return detail::compose<A, B, 1>();
}
template <Reference A, Reference B>
  requires(Specified<A> || Specified<B>)
constexpr auto operator/(A, B) {
  return detail::compose<A, B, -1>();
}

template <auto R, class Rep = double> struct quantity {
  using rep = Rep;
  using ref_type = std::remove_cv_t<decltype(R)>;
  static constexpr auto reference = R;
  static constexpr auto unit = detail::unit_of<ref_type>();
  static constexpr auto quantity_spec = detail::spec_of<ref_type>();
  static constexpr detail::dimension_tag<R.dim> dimension{};
  static constexpr bool number = unit == one && !quantity_spec.restricted;
  using axes = component_vectors<quantity_spec>;
  Rep v;
  constexpr quantity() = default;
  template <class T>
    requires(unit == one && std::is_arithmetic_v<T> && std::is_convertible_v<T, Rep> &&
             (!std::is_integral_v<Rep> || !std::is_floating_point_v<T>))
  constexpr explicit(!number) quantity(T x) : v(Rep(x)) {}
  constexpr quantity(Rep x, ref_type) : v(x) {}
  template <class T>
    requires(std::is_integral_v<Rep> && std::is_floating_point_v<T>)
  quantity(T, ref_type) = delete;
  template <class X, class Z>
    requires requires { requires(X::quantity_spec == axes::x && Z::quantity_spec == axes::z); }
  constexpr quantity(X x, Z z) : v(x.numerical_value_in(unit), z.numerical_value_in(unit)) {}
  template <std::size_t I> constexpr auto get() const {
    static_assert(I < 2);
    if constexpr (I == 0)
      return v[0] * axes::x[unit];
    else
      return v[1] * axes::z[unit];
  }
  // The explicit number constructor also accepts a unit-one quantity
  // through its explicit conversion to Rep. A raw float is still rejected.
  template <auto S, class T>
    requires(detail::constructible<decltype(S), ref_type>() && std::is_convertible_v<T, Rep> &&
             ((unit == one && quantity<S, T>::unit == one) ||
              detail::scalable<decltype(quantity<S, T>::unit), decltype(unit), T, Rep>()))
  constexpr explicit(!detail::implicit<decltype(S), ref_type>() ||
                     (std::is_integral_v<Rep> && std::is_floating_point_v<T>))
      quantity(const quantity<S, T> &q)
      : v(Rep(detail::convert<decltype(q.unit), decltype(unit), Rep>(q.v))) {}
  template <class T>
    requires(unit == one && std::is_constructible_v<T, Rep>)
  constexpr explicit operator T() const {
    return T(v);
  }
  static constexpr quantity zero() { return {}; }
  static constexpr quantity max() { return {std::numeric_limits<Rep>::max(), R}; }
  static constexpr quantity min() { return {std::numeric_limits<Rep>::lowest(), R}; }
  template <Unit U>
    requires((U::dim == R.dim || U::dim == detail::physical(R.dim)) &&
             detail::scalable<decltype(unit), U, Rep>())
  constexpr Rep numerical_value_in(U) const {
    return Rep(detail::convert<decltype(unit), U>(v));
  }
  constexpr const Rep &numerical_value_ref_in(decltype(unit)) const & { return v; }
  constexpr Rep &numerical_value_ref_in(decltype(unit)) & { return v; }
  template <Unit U>
    requires((U::dim == R.dim || U::dim == detail::physical(R.dim)) &&
             detail::scalable<decltype(unit), U, Rep>())
  constexpr auto in(U u) const {
    if constexpr (Unit<ref_type>)
      return quantity<U{}, Rep>{numerical_value_in(u), u};
    else
      return quantity<mp_units::reference<quantity_spec, U{}>{}, Rep>{numerical_value_in(u), {}};
  }
  auto magnitude() const
    requires detail::Vector<Rep>
  {
    return v.magnitude() * unit;
  }
  auto magnitude() const
    requires std::is_arithmetic_v<Rep>
  {
    return std::abs(v) * unit;
  }
  constexpr quantity &operator++() {
    ++v;
    return *this;
  }
  constexpr quantity operator++(int) {
    auto old = *this;
    ++v;
    return old;
  }
  constexpr quantity operator-() const { return {-v, R}; }
  constexpr quantity operator+() const { return *this; }
  constexpr quantity &operator+=(quantity b) {
    v += b.v;
    return *this;
  }
  constexpr quantity &operator-=(quantity b) {
    v -= b.v;
    return *this;
  }
  template <detail::RealScalar T>
    requires(!std::is_integral_v<Rep> || !std::is_floating_point_v<T>)
  constexpr quantity &operator*=(T f) {
    v *= f;
    return *this;
  }
  template <detail::RealScalar T>
    requires(!std::is_integral_v<Rep> || !std::is_floating_point_v<T>)
  constexpr quantity &operator/=(T f) {
    v /= f;
    return *this;
  }
  template <auto S, class T>
    requires(detail::compatible<ref_type, decltype(S)>())
  constexpr bool operator==(const quantity<S, T> &q) const {
    if constexpr (unit == q.unit)
      return v == q.v;
    else {
      using U = decltype(detail::common_unit<decltype(unit), decltype(q.unit)>());
      return detail::convert<decltype(unit), U, T>(v) == detail::convert<decltype(q.unit), U, Rep>(q.v);
    }
  }
  template <auto S, class T>
    requires(detail::compatible<ref_type, decltype(S)>())
  constexpr auto operator<=>(const quantity<S, T> &q) const {
    if constexpr (unit == q.unit)
      return v <=> q.v;
    else {
      using U = decltype(detail::common_unit<decltype(unit), decltype(q.unit)>());
      return detail::convert<decltype(unit), U, T>(v) <=> detail::convert<decltype(q.unit), U, Rep>(q.v);
    }
  }
  constexpr bool operator==(detail::zero) const { return v == Rep{}; }
  constexpr auto operator<=>(detail::zero) const { return v <=> Rep{}; }
  template <detail::RealScalar T>
    requires number
  constexpr bool operator==(T x) const {
    return v == x;
  }
  template <detail::RealScalar T>
    requires number
  constexpr auto operator<=>(T x) const {
    return v <=> x;
  }
};
template <class T>
concept Quantity = requires {
  typename T::ref_type;
  typename T::rep;
  T::reference;
};
template <class T, auto Spec>
concept QuantityOf = Quantity<T> && (T::quantity_spec == Spec);
template <class T>
concept Representation = detail::RealScalar<T> || detail::Vector<T>;
template <Representation T, Reference U> constexpr auto operator*(T x, U u) { return quantity<U{}, T>{x, u}; }
template <Representation T, Reference U> constexpr auto operator/(T x, U u) { return x * (one / u); }
template <Quantity Q, class T>
  requires(Representation<T> || std::convertible_to<T, float>)
constexpr auto operator*(Q q, T x) {
  return (q.v * x) * Q::reference;
}
template <Representation T, Quantity Q> constexpr auto operator*(T x, Q q) {
  return (x * q.v) * Q::reference;
}
template <Quantity Q, detail::RealScalar T> constexpr auto operator/(Q q, T x) {
  return (q.v / x) * Q::reference;
}
template <detail::RealScalar T, Quantity Q> constexpr auto operator/(T x, Q q) {
  return (x / q.v) * (one / Q::reference);
}
template <Quantity Q, Reference U> constexpr auto operator*(Q q, U u) { return q.v * (Q::reference * u); }
template <Quantity Q, Reference U> constexpr auto operator/(Q q, U u) { return q.v * (Q::reference / u); }
template <Quantity A, Quantity B> constexpr auto operator*(A a, B b) {
  return (a.v * b.v) * (A::reference * B::reference);
}
template <Quantity A, Quantity B> constexpr auto operator/(A a, B b) {
  return (a.v / b.v) * (A::reference / B::reference);
}
template <Quantity A, Quantity B>
  requires(detail::compatible<typename A::ref_type, typename B::ref_type>())
constexpr auto operator+(A a, B b) {
  if constexpr (__is_same(typename A::ref_type, typename B::ref_type))
    return (a.v + b.v) * A::reference;
  else {
    constexpr auto ref = detail::common_reference<typename A::ref_type, typename B::ref_type>();
    using U = decltype(get_unit(ref));
    return (detail::convert<decltype(A::unit), U, typename B::rep>(a.v) +
            detail::convert<decltype(B::unit), U, typename A::rep>(b.v)) *
           ref;
  }
}
template <Quantity A, Quantity B>
  requires(detail::compatible<typename A::ref_type, typename B::ref_type>())
constexpr auto operator-(A a, B b) {
  if constexpr (__is_same(typename A::ref_type, typename B::ref_type))
    return (a.v - b.v) * A::reference;
  else {
    constexpr auto ref = detail::common_reference<typename A::ref_type, typename B::ref_type>();
    using U = decltype(get_unit(ref));
    return (detail::convert<decltype(A::unit), U, typename B::rep>(a.v) -
            detail::convert<decltype(B::unit), U, typename A::rep>(b.v)) *
           ref;
  }
}
template <Quantity Q, detail::RealScalar T>
  requires Q::number
constexpr auto operator+(Q q, T x) {
  return (q.v + x) * one;
}
template <detail::RealScalar T, Quantity Q>
  requires Q::number
constexpr auto operator+(T x, Q q) {
  return (x + q.v) * one;
}
template <Quantity Q, detail::RealScalar T>
  requires Q::number
constexpr auto operator-(Q q, T x) {
  return (q.v - x) * one;
}
template <detail::RealScalar T, Quantity Q>
  requires Q::number
constexpr auto operator-(T x, Q q) {
  return (x - q.v) * one;
}
template <auto Spec, Quantity Q>
  requires(Spec.dim == Q::unit.dim && detail::can_specify<std::remove_cv_t<decltype(Q::quantity_spec)>,
                                                          std::remove_cv_t<decltype(Spec)>, true>())
constexpr auto quantity_cast(Q q) {
  return q.v * Spec[Q::unit];
}
template <class T, Quantity Q> constexpr auto value_cast(Q q) { return T(q.v) * Q::reference; }
template <auto R, class T> constexpr auto delta(T x) { return x * R; }
using std::abs;
template <Quantity Q> constexpr auto abs(Q q) { return std::abs(q.v) * Q::reference; }
template <Quantity Q> constexpr auto magnitude(Q q) { return q.magnitude(); }
template <int N, Quantity Q> constexpr auto pow(Q q) {
  return typename Q::rep(std::pow(q.v, N)) * pow<N>(Q::unit);
}
template <Quantity Q> constexpr bool isfinite(Q q) { return std::isfinite(q.v); }
template <Quantity Q> constexpr auto sqrt(Q q) { return std::sqrt(q.v) * pow<1, 2>(Q::unit); }
template <Quantity Q> constexpr auto fmod(Q a, Q b) { return std::fmod(a.v, b.v) * Q::reference; }
template <Quantity Q> constexpr auto hypot(Q a, Q b) { return std::hypot(a.v, b.v) * Q::reference; }
template <Quantity Q> constexpr auto hypot(Q a, Q b, Q c) { return std::hypot(a.v, b.v, c.v) * Q::reference; }
template <Quantity A, Quantity B, Quantity C>
  requires(A::unit *B::unit == C::unit)
constexpr auto fma(A a, B b, C c) {
  return std::fma(a.v, b.v, c.v) * C::reference;
}
template <auto U, Quantity Q> constexpr auto floor(Q q) { return std::floor(q.numerical_value_in(U)) * U; }
template <auto U, Quantity Q>
  requires(Q::unit.dim == U.dim)
constexpr auto ceil(Q q) {
  if constexpr (std::is_integral_v<typename Q::rep>) {
    constexpr auto scale = Q::unit / U;
    static_assert(scale.num == 1 && scale.pi == 0);
    return typename Q::rep(q.v / scale.den + (q.v % scale.den > 0)) * U;
  } else
    return std::ceil(q.numerical_value_in(U)) * U;
}

template <auto Spec> struct absolute_point_origin {
  static constexpr auto origin_spec = Spec;
};
namespace si {
inline constexpr struct ice_point_t : absolute_point_origin<detail::anonymous_spec<detail::temperature>{}> {
} ice_point;
} // namespace si
template <Reference T> constexpr auto default_point_origin(T) {
  if constexpr (__is_same(T, si::degree_Celsius_t))
    return si::ice_point;
  else
    return absolute_point_origin<detail::spec_of<T>()>{};
}
template <auto From, auto To> inline constexpr auto frame_projection = nullptr;
template <auto R, auto Origin = default_point_origin(R), class Rep = double> struct quantity_point {
  using rep = Rep;
  using quantity_type = quantity<R, Rep>;
  static constexpr auto reference = R;
  static constexpr auto unit = quantity_type::unit;
  static constexpr auto quantity_spec = quantity_type::quantity_spec;
  static constexpr auto dimension = quantity_type::dimension;
  static constexpr auto point_origin = Origin;
  quantity_type q;
  constexpr quantity_point() = default;
  constexpr explicit quantity_point(quantity_type d) : q(d) {}
  constexpr quantity_point(quantity_type d, decltype(Origin)) : q(d) {}
  template <auto S, class T>
    requires std::is_convertible_v<quantity<S, T>, quantity_type>
  constexpr quantity_point(const quantity_point<S, Origin, T> &p) : q(p.q) {}
  constexpr quantity_type &quantity_ref_from(decltype(Origin)) & { return q; }
  constexpr const quantity_type &quantity_ref_from(decltype(Origin)) const & { return q; }
  constexpr quantity_type delta_from(decltype(Origin)) const { return q; }
  constexpr quantity_type delta_from_zero() const { return q; }
  constexpr quantity_type operator-(decltype(Origin)) const { return q; }
  template <Unit U>
    requires(U::dim == R.dim)
  constexpr Rep numerical_value_in(U u) const {
    return q.numerical_value_in(u);
  }
  template <class Target, class... Args> constexpr auto point_for(Target, const Args &...args) const {
    return frame_projection<Origin, Target{}>(*this, args...);
  }
  constexpr quantity_point &operator+=(quantity_type d) {
    q += d;
    return *this;
  }
  constexpr quantity_point &operator-=(quantity_type d) {
    q -= d;
    return *this;
  }
  // Do not narrow a double displacement to the point's float before adding.
  template <Quantity D>
    requires std::is_convertible_v<D, quantity_type>
  constexpr auto operator+(D d) const {
    auto sum = q + d;
    return quantity_point<R, Origin, typename decltype(sum)::rep>{sum, Origin};
  }
  template <Quantity D>
    requires std::is_convertible_v<D, quantity_type>
  constexpr auto operator-(D d) const {
    auto diff = q - d;
    return quantity_point<R, Origin, typename decltype(diff)::rep>{diff, Origin};
  }
  template <auto S, class T>
    requires std::is_convertible_v<quantity<S, T>, quantity_type>
  constexpr auto operator-(quantity_point<S, Origin, T> p) const {
    return q - p.q;
  }
  constexpr bool operator==(const quantity_point &p) const { return q == p.q; }
  constexpr auto operator<=>(const quantity_point &p) const { return q <=> p.q; }
};
template <class T>
concept QuantityPoint = requires {
  typename T::quantity_type;
  T::point_origin;
};
template <class T, auto Spec>
concept QuantityPointOf = QuantityPoint<T> && (T::quantity_spec == Spec);
template <QuantityPoint P> constexpr bool isfinite(P p) { return isfinite(p.q); }
template <Quantity D, QuantityPoint P>
  requires std::is_convertible_v<D, typename P::quantity_type>
constexpr auto operator+(D d, P p) {
  return p + d;
}
template <class T, QuantityPoint P> constexpr auto value_cast(P p) {
  return quantity_point<P::reference, P::point_origin, T>{value_cast<T>(p.q), P::point_origin};
}
template <class O, Quantity Q>
  requires(O::origin_spec.dim == Q::unit.dim)
constexpr auto operator+(O o, Q d) {
  return quantity_point<Q::reference, O{}, typename Q::rep>{d, o};
}
template <auto R, class T> constexpr auto point(T x) { return default_point_origin(R) + x * R; }
} // namespace mp_units
template <auto R, class Rep>
struct std::numeric_limits<mp_units::quantity<R, Rep>> : std::numeric_limits<Rep> {
  using Q = mp_units::quantity<R, Rep>;
  static constexpr Q max() noexcept { return Q::max(); }
  static constexpr Q min() noexcept { return Q::min(); }
  static constexpr Q lowest() noexcept { return {std::numeric_limits<Rep>::lowest(), R}; }
  static constexpr Q epsilon() noexcept { return {std::numeric_limits<Rep>::epsilon(), R}; }
  static constexpr Q infinity() noexcept { return {std::numeric_limits<Rep>::infinity(), R}; }
  static constexpr Q quiet_NaN() noexcept { return {std::numeric_limits<Rep>::quiet_NaN(), R}; }
};
template <auto R, class Rep>
  requires requires { mp_units::component_vectors<R.spec>::x; }
struct std::tuple_size<mp_units::quantity<R, Rep>> : std::integral_constant<std::size_t, 2> {};
template <std::size_t I, auto R, class Rep> struct std::tuple_element<I, mp_units::quantity<R, Rep>> {
  using type = decltype(mp_units::quantity<R, Rep>{}.template get<I>());
};

#include <ftl/unit_symbols.h>
