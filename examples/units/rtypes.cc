#include <moppe/terrain/river.hh>
#include <type_traits>
using namespace moppe;
using Product=decltype(1.0f*scale_factor[one]*(1.0f*u::m));
using Quotient=decltype((1.0f*u::m)/(1.0f*scale_factor[one]));
static_assert(!std::is_same_v<Product,Quotient>);
static_assert(!std::is_same_v<Product,meters_t>);
static_assert(!std::is_same_v<Quotient,meters_t>);
static_assert(sizeof(decltype(1.0*u::m))==sizeof(double));
static_assert(sizeof(meters_t)==sizeof(float));
