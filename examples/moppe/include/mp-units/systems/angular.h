#pragma once
#include <mp-units/framework.h>
namespace mp_units::angular {
using si::degree;
template <Quantity Q> constexpr auto sin(Q a) { return std::sin(a.numerical_value_in(radian)); }
template <Quantity Q> constexpr auto cos(Q a) { return std::cos(a.numerical_value_in(radian)); }
} // namespace mp_units::angular
