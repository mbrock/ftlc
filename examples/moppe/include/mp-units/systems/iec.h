#pragma once
#include <mp-units/framework.h>
namespace mp_units {
namespace isq {
inline constexpr struct storage_capacity : spec_base<detail::storage> {
} storage_capacity;
} // namespace isq
namespace iec {
inline constexpr unit<detail::storage> byte{};
}
template <int Base, int N> inline constexpr auto mag_power = pow<N>(mag_ratio<Base, 1>);
} // namespace mp_units
