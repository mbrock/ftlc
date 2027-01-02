#include <moppe/gfx/math.hh>
#include <type_traits>

using namespace moppe;
static_assert(sizeof(position_t) == 16 && alignof(position_t) == 16);
static_assert(sizeof(velocity_t) == sizeof(Vec3));
static_assert(!std::is_same_v<direction_t,displacement_t>);

int main() {
  const auto at = position(Vec3(7, -11, 3));
  const auto by = along(unit_direction(Vec3(0, -1, 0)), 4.f * u::m);
  const auto to = at + as_move(by);
  if ((to - at).numerical_value_in(u::m) != Vec3(0, -4, 0)) return 1;
  if (to.quantity_ref_from(to.point_origin).numerical_value_in(u::m) != Vec3(7, -15, 3)) return 2;
  const auto d = displacement(Vec3(-7, 4, 15));
  const auto v = d / (2.f * u::s);
  if (v.numerical_value_in(u::m/u::s) != Vec3(-3.5f, 2, 7.5f)) return 3;
  if ((v * (4.f * u::s)).numerical_value_in(u::m) != Vec3(-14, 8, 30)) return 4;
}
