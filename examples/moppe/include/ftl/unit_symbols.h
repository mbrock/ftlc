#pragma once
#include <format>

// Portable spelling used by Moppe's Arrow column metadata.
namespace mp_units::detail {
inline std::string product(dim_t d, bool units, const char *time_unit = "s") {
  std::string top, bottom;
  auto append = [&](const char *text, int shift) {
    int power = exponent(d, shift);
    if (!power)
      return;
    bool inverse = units && power < 0;
    auto &out = inverse ? bottom : top;
    if (units && !out.empty())
      out += ' ';
    out += text;
    if (inverse)
      power = -power;
    if (power != 2) {
      out += '^';
      if (power % 2)
        out += "(" + std::to_string(power) + "/2)";
      else
        out += std::to_string(power / 2);
    }
  };
  append(units ? "m" : "L", 0);
  append(units ? "kg" : "M", 12);
  append(units ? time_unit : "T", 6);
  append(units ? "K" : "Q", 18);
  if (units)
    append("rad", 24);
  append(units ? "pt" : "P", 30);
  append(units ? "px" : "Px", 36);
  append(units ? "step" : "#", 42);
  append(units ? "unit" : "@", 48);
  append(units ? "B" : "I", 54);
  if (top.empty() && (!units || !bottom.empty()))
    top = "1";
  if (!bottom.empty())
    top += "/" + bottom;
  return top;
}
template <dim_t D> inline std::string symbol_for(dimension_tag<D>) { return product(D, false); }
template <Unit U> inline std::string symbol_for(U u) {
  if constexpr (requires { U::symbol; })
    return U::symbol.data;
  else if constexpr (u == percent)
    return "%";
  else if constexpr (u == si::degree)
    return "deg";
  else if constexpr (u == si::newton)
    return "N";
  else if constexpr (u == si::pascal)
    return "Pa";
  else if constexpr (u == si::joule)
    return "J";
  else if constexpr (u == si::watt)
    return "W";
  else if constexpr (u == si::unit_symbols::km)
    return "km";
  else if constexpr (u == si::unit_symbols::mm)
    return "mm";
  else if constexpr (u == si::hour)
    return "h";
  else if constexpr (u == si::unit_symbols::km / si::hour)
    return "km/h";
  else if constexpr (U::num == 31557600 || U::den == 31557600)
    return product(U::dim, true, "a");
  else {
    static_assert(U::num == 1 && U::den == 1 && U::pi == 0, "unknown scale in portable unit symbol");
    return product(U::dim, true);
  }
}
struct symbol_format {
  constexpr auto parse(std::format_parse_context &ctx) {
    auto i = ctx.begin();
    if (i != ctx.end() && *i == 'P')
      ++i;
    return i;
  }
  template <class T, class C> auto format(T t, C &ctx) const {
    return std::format_to(ctx.out(), "{}", symbol_for(t));
  }
};
} // namespace mp_units::detail
template <mp_units::Unit U> struct std::formatter<U, char> : mp_units::detail::symbol_format {};
template <mp_units::detail::dim_t D>
struct std::formatter<mp_units::detail::dimension_tag<D>, char> : mp_units::detail::symbol_format {};
