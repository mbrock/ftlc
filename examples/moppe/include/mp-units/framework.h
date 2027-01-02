#pragma once
#include <ftl/units.h>

#define QUANTITY_SPEC(Name, ...) \
  inline constexpr struct Name final : ::mp_units::quantity_spec<__VA_ARGS__> {} Name
