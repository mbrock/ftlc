#pragma once
#include <moppe/gfx/vector.hh>
#ifdef REAL
#include <mp-units/systems/isq/mechanics.h>
#endif

namespace moppe {
using namespace mp_units;
namespace u = si::unit_symbols;
using meters_t = quantity<u::m,float>;
using displacement_t = quantity<isq::displacement[u::m],Vec3>;
using velocity_t = quantity<isq::velocity[u::m/u::s],Vec3>;
using acceleration_t = quantity<isq::acceleration[u::m/u::s/u::s],Vec3>;
using force_t = quantity<isq::force[si::newton],Vec3>;
#ifdef REAL
QUANTITY_SPEC(direction,mp_units::dimensionless,mp_units::quantity_tensor_order::vector,mp_units::subkind);
using direction_t = quantity<direction[one],Vec3>;
inline constexpr auto origin = default_point_origin(isq::position_vector[u::m]);
using position_t = quantity_point<isq::position_vector[u::m],origin,Vec3>;
using plan_position_t = quantity_point<isq::position_vector[u::m],origin,Vec2>;
#else
using direction_t = quantity<measure<0,heading>{},Vec3>;
struct world_origin {};
struct plan_origin {};
using position_t = quantity_point<isq::position_vector[u::m],world_origin{},Vec3>;
using plan_position_t = quantity_point<isq::position_vector[u::m],plan_origin{},Vec2>;
#endif
inline position_t position(Vec3 v) {return position_t(v*isq::position_vector[u::m]);}
inline plan_position_t plan_position(float x,float z) {
  return plan_position_t(Vec2(x,z)*isq::position_vector[u::m]);
}
inline auto plan_displacement(Vec2 v) {return v*isq::displacement[u::m];}
inline displacement_t displacement(Vec3 v) {return v*isq::displacement[u::m];}
inline velocity_t velocity(Vec3 v) {return v*isq::velocity[u::m/u::s];}
inline auto as_move(displacement_t d) {return d.numerical_value_in(u::m)*isq::position_vector[u::m];}
inline direction_t unit_direction(Vec3 v) {return v*direction_t::reference;}
inline displacement_t along(direction_t way, meters_t length) {
  return displacement(way.numerical_value_in(one)*length.numerical_value_in(u::m));
}
#ifdef REAL
inline auto dot(displacement_t a, displacement_t b) {
  return dot(a.numerical_value_in(u::m),b.numerical_value_in(u::m))*(a.reference*b.reference);
}
inline auto cross(displacement_t a, displacement_t b) {
  return cross(a.numerical_value_in(u::m),b.numerical_value_in(u::m))*(a.reference*b.reference);
}
#else
inline auto dot(displacement_t a, displacement_t b) {return dot(a.v,b.v)*(u::m*u::m);}
inline auto cross(displacement_t a, displacement_t b) {return cross(a.v,b.v)*measure<2,area_vector>{};}
#endif
inline float sin(radians_t a) {return cr::sin(radians_in(a));}
inline float cos(radians_t a) {return cr::cos(radians_in(a));}
inline float tan(radians_t a) {return cr::tan(radians_in(a));}
}
