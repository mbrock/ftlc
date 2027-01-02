//@section ftl/units.h
namespace ftl::units {
template<int L, int T, int K=0> struct unit {
  static constexpr bool scaled_length = L==1 && T==0 && (K==1 || K==-1);
};
namespace si {
inline constexpr unit<1,0> metre{};
inline constexpr unit<0,1> second{};
}
inline constexpr unit<0,0> one{};
struct scale_kind {
  constexpr unit<0,0,1> operator[](unit<0,0>) const { return {}; }
};
template<int L,int T,int M,int S> constexpr unit<L+M,T+S> operator*(unit<L,T>,unit<M,S>) {return {};}
template<int L,int T,int M,int S> constexpr unit<L-M,T-S> operator/(unit<L,T>,unit<M,S>) {return {};}
template<auto U, class R> struct quantity {
  R v;
  constexpr quantity() = default;
  constexpr quantity(R x,decltype(U)) : v(x) {}
  constexpr operator quantity<si::metre,R>() const requires (U.scaled_length) {return {v,si::metre};}
  constexpr R numerical_value_in(decltype(U)) const {return v;}
  constexpr bool operator<(quantity b) const {return v<b.v;}
  constexpr bool operator<=(quantity b) const {return v<=b.v;}
  constexpr bool operator>(quantity b) const {return v>b.v;}
};
template<class R,int L,int T,int K> requires (__is_same(R,float) || __is_same(R,double))
constexpr auto operator*(R a,unit<L,T,K> u) {return quantity<unit<L,T,K>{},R>{a,u};}
template<auto U> constexpr auto operator*(float a,quantity<U,float> b) {return quantity<U,float>{a*b.v,U};}
template<auto U,int L,int T> constexpr auto operator*(quantity<U,float> a,unit<L,T> b) {return a.v*(U*b);}
template<auto U,int L,int T> constexpr auto operator/(quantity<U,float> a,unit<L,T> b) {return a.v*(U/b);}
template<auto U,auto V> constexpr auto operator*(quantity<U,float> a,quantity<V,float> b) {return (a.v*b.v)*(U*V);}
template<auto U,auto V> constexpr auto operator/(quantity<U,float> a,quantity<V,float> b) {return (a.v/b.v)*(U/V);}
constexpr auto operator*(unit<0,0,1>,unit<1,0>) {return unit<1,0,1>{};}
constexpr auto operator/(unit<1,0>,unit<0,0,1>) {return unit<1,0,-1>{};}
inline auto sqrt(quantity<one,float> x) {return __builtin_sqrtf(x.v)*one;}
inline auto sqrt(quantity<si::metre*si::metre,float> x) {return __builtin_sqrtf(x.v)*si::metre;}
}
