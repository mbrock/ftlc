// Run this same program under FTLC with the replacement, and Clang with
// upstream mp-units. No patched sources, generated shaders or SDL required.
#include <moppe/shared/game_clock.hh>
#include <moppe/terrain/domain.hh>
#include <moppe/terrain/sediment_transport.hh>
#include <moppe/terrain/torus.hh>

#include <bit>
#include <cstdio>
#include <type_traits>

using namespace moppe;

template <class From, class To> void pair(const char *a, const char *b) {
  std::printf("%s -> %s: %d%d%d%d%d%d%d%d", a, b, requires(From x, To y) { x + y; },
              requires(From x, To y) { x == y; }, std::is_convertible_v<From, To>,
              std::is_constructible_v<To, From>, requires(From x) { x.numerical_value_in(To::unit); },
              requires(From x) { x.in(To::unit); }, requires(From x) { x *= 1.1f; },
              std::is_constructible_v<From, float>);
  if constexpr (requires(From x, To y) { x + y; }) {
    using Sum = decltype(From{} + To{});
    std::printf("%d%d", std::is_same_v<Sum, From>, std::is_same_v<Sum, To>);
  }
  std::puts("");
}

using dx = decltype(velocity_t{} * seconds_t{});
using dv = decltype(acceleration_t{} * seconds_t{});
using vel = decltype(displacement_t{} / seconds_t{});
using acc = decltype(velocity_t{} / seconds_t{});
using neutral = decltype(grade_t{} / grade_t{});
using squared = decltype(grade_t{} * grade_t{});
using slope_length = decltype(grade_t{} * meters_t{});
using int_m = mp_units::quantity<u::m, int>;
using int_km = mp_units::quantity<u::km, int>;
using float_km = mp_units::quantity<u::km, float>;

// Check both orders, including sibling kinds and common references. The
// strings name public aliases so the comparison ignores ABI-specific names.
#define LENGTHS(F) F(meters_t) F(meters_f64_t) F(float_km) F(int_m) F(int_km) F(terrain::ElevationChange) \
  F(terrain::SedimentThickness) F(x_displacement_t) F(z_displacement_t) F(slope_length) F(pixels_t) F(points_t)
#define RATIOS(F) F(magnitude_t) F(grade_t) F(proportion_t) F(opacity_t) F(probability_t) F(heading_t) \
  F(inclination_t) F(radians_t) F(terrain::IterationCount) F(neutral) F(squared)
#define VECTORS(F) F(spatial_extent_t) F(displacement_t) F(dx) F(velocity_t) F(dv) F(vel) F(acceleration_t) \
  F(acc) F(direction_t)
#define TIMES(F) F(age_t) F(seconds_t) F(julian_years_t) F(hours_t) F(duration_t) F(angular_velocity_t)
#define CELL(T) pair<A, T>(name, #T);
template <class A> void lengths(const char *name) { LENGTHS(CELL) }
template <class A> void ratios(const char *name) { RATIOS(CELL) }
template <class A> void vectors(const char *name) { VECTORS(CELL) }
template <class A> void times(const char *name) { TIMES(CELL) }
#define LENGTH(T) lengths<T>(#T);
#define RATIO(T) ratios<T>(#T);
#define VECTOR(T) vectors<T>(#T);
#define TIME(T) times<T>(#T);

template <auto U, auto V, class Rep> void scale(const char *name) {
  unsigned long long sum = 1;
  for (int i = -100000; i < 100000; ++i) {
    Rep x = Rep(i) / Rep(23);
    Rep y = (x * U).numerical_value_in(V);
    using Bits = std::conditional_t<sizeof(Rep) == 4, unsigned int, unsigned long long>;
    sum = sum * 33 + std::bit_cast<Bits>(y);
  }
  std::printf("%s %d %llx\n", name, int(sizeof(Rep)), sum);
}
#define SCALE(A, B) scale<A, B, float>(#A " -> " #B); scale<A, B, double>(#A " -> " #B)

template <class From, class To> concept Castable = requires(From q) { mp_units::quantity_cast<To::quantity_spec>(q); };
template <class From, class To> concept CanName = requires(From q) { To::quantity_spec(q); };
template <class A, class B> concept Adds = requires(A a, B b) { a + b; };
static_assert(!Castable<grade_t, proportion_t> && !Castable<x_displacement_t, z_displacement_t>);
static_assert(Castable<heading_t, inclination_t> && !CanName<heading_t, inclination_t>);
static_assert(!Adds<position_t, displacement_t> && !Adds<position_t, position_t>);
static_assert(Adds<plan_position_t, plan_displacement_t> && !Adds<plan_position_t, displacement_t>);
static_assert(!std::is_convertible_v<terrain::torus_position_t, position_t>);
static_assert(!std::is_constructible_v<plan_displacement_t, z_displacement_t, x_displacement_t>);
static_assert(!std::is_convertible_v<float, grade_t> && !std::is_constructible_v<int_m, meters_t>);
static_assert(!std::is_constructible_v<terrain::IterationCount, float>);
static_assert(sizeof(position_t) == sizeof(Vec3) && sizeof(meters_t) == sizeof(float));
static_assert((1 * u::km + 1 * u::m).numerical_value_in(u::m) == 1001);
// Narrowing the offset before adding changed the first erosion step.
constexpr auto moved = terrain::SurfaceElevation{} + 1.0000000001 * u::m;
static_assert(std::is_same_v<typename decltype(moved)::rep, double>);
static_assert(moved.numerical_value_in(u::m) > 1.0);

int main() {
  LENGTHS(LENGTH) RATIOS(RATIO) VECTORS(VECTOR) TIMES(TIME)
  SCALE(si::degree, si::radian);
  SCALE(si::radian, si::degree);
  SCALE(u::km / u::h, u::m / u::s);
  SCALE(u::m / u::s, u::km / u::h);
  SCALE(u::m, u::mm);
  SCALE(u::mm, u::m);
  SCALE(u::m, u::km);
  SCALE(si::second, si::hour);
  SCALE(astronomy::Julian_year, si::second);
  SCALE(si::second, astronomy::Julian_year);
  SCALE(one, mp_units::percent);
  SCALE(mp_units::percent, one);
}
