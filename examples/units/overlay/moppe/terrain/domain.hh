#pragma once
#ifdef REAL
#include <mp-units/framework.h>
#include <mp-units/systems/si/core.h>
#include <mp-units/math.h>
namespace moppe {
QUANTITY_SPEC(scale_factor,mp_units::dimensionless,mp_units::non_negative,mp_units::subkind);
}
#else
#ifdef EMBED
#include <ftl/units.h>
#else
#ifdef PORTABLE_DIMENSIONS
#include <portable.hh>
#endif
#include <units.hpp>
#endif
namespace mp_units = ftl::units;
namespace moppe { inline constexpr mp_units::scale_kind scale_factor{}; }
#endif
namespace moppe {
using namespace mp_units;
namespace u {
inline constexpr auto m=si::metre;
inline constexpr auto m2=m*m;
inline constexpr auto s=si::second;
}
using meters_t=quantity<u::m,float>;
using square_meters_t=quantity<u::m2,float>;
using scale_factor_t=quantity<scale_factor[one],float>;
}
