#include <ftl/units.h>
#include <type_traits>
using namespace ftl::units;
using namespace si;
static_assert(__builtin_ftl_dimension(0x7f00800100ffffLL,0x000100ff010101LL,1)==0x7f018000010000LL);
static_assert(__builtin_ftl_dimension(0,0x01000000000001LL,-1)==0xff0000000000ffLL);
static_assert(std::is_same_v<decltype(metre/second*second),measure<1>>);
static_assert(std::is_same_v<decltype(measure<65536>{}*metre/second/second),measure<0x1fe01>>);
static_assert(!QuantityOf<quantity<metre,float>,isq::duration>);
static_assert(!QuantityOf<quantity<second,int>,isq::velocity>);
