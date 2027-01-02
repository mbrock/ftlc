//@section ftl/units.h
namespace ftl::units {
// Signed bytes, least significant first: length, time, mass, current,
// temperature, amount, luminous intensity. K is independent of dimension.
enum kind { plain, scale, scaled, inverse_scaled, angle, degrees, offset,
            location, speed_vector, acceleration_vector, force_vector,
            heading, area_vector };
template<long long D, kind K = plain, int S = 1> struct measure {
  static constexpr long long dimension = D;
  static constexpr kind spec = K;
  static constexpr int factor = S;
};
inline constexpr measure<0> one{};
namespace si {
inline constexpr measure<1> metre{};
inline constexpr measure<256> second{};
inline constexpr measure<0,angle> radian{};
inline constexpr measure<0x1fe01> newton{};
namespace unit_symbols {
inline constexpr measure<1> m{};
inline constexpr measure<256> s{};
inline constexpr measure<1,plain,1000> km{};
inline constexpr measure<0,degrees> deg{};
}
}
template<long long D,kind K> struct specification {
  static constexpr long long dimension = D;
  static constexpr kind spec = K;
  template<int S> constexpr measure<D,K,S> operator[](measure<D,plain,S>) const { return {}; }
};
using scale_kind = specification<0,scale>;
namespace isq {
inline constexpr specification<1,offset> displacement{};
inline constexpr specification<1,location> position_vector{};
inline constexpr specification<256,plain> duration{};
inline constexpr specification<0xff01,speed_vector> velocity{};
inline constexpr specification<0xfe01,acceleration_vector> acceleration{};
inline constexpr specification<0x1fe01,force_vector> force{};
}
template<long long A,long long B> constexpr auto operator*(measure<A>,measure<B>) {
  return measure<__builtin_ftl_dimension(A,B,1)>{};
}
template<long long A,long long B> constexpr auto operator/(measure<A>,measure<B>) {
  return measure<__builtin_ftl_dimension(A,B,-1)>{};
}
constexpr auto operator*(measure<0,scale>,measure<1>) {return measure<1,scaled>{};}
constexpr auto operator/(measure<1>,measure<0,scale>) {return measure<1,inverse_scaled>{};}
constexpr auto operator/(measure<1,offset>,measure<256>) {return measure<0xff01,speed_vector>{};}
constexpr auto operator*(measure<0xff01,speed_vector>,measure<256>) {return measure<1,offset>{};}
constexpr auto operator*(measure<0,heading>,measure<1>) {return measure<1,offset>{};}

enum class quantity_tensor_order { scalar, vector };
template<class R> concept VectorRep = requires(const R& r) { r[0]; r.magnitude(); };
template<class R> concept ScalarRep = __is_same(R,int) || __is_same(R,float) || __is_same(R,double);
template<class R,quantity_tensor_order O> concept RepresentationOf =
  (O == quantity_tensor_order::vector ? VectorRep<R> : ScalarRep<R>);

template<auto U,class R> struct quantity {
  using rep = R;
  static constexpr auto reference = U;
  static constexpr measure<U.dimension,(U.spec==angle || U.spec==degrees ? U.spec : plain),U.factor> unit{};
  R v;
  constexpr quantity() = default;
  constexpr quantity(R x,decltype(U)) : v(x) {}
  constexpr operator quantity<si::metre,R>() const requires (U.spec==scaled || U.spec==inverse_scaled) {
    return {v,si::metre};
  }
  constexpr operator quantity<si::radian,float>() const requires (U.spec==degrees) {
    return {float(v*0.017453292519943295),si::radian};
  }
  constexpr R numerical_value_in(decltype(unit)) const {return v;}
  constexpr const R& numerical_value_ref_in(decltype(unit)) const & {return v;}
  constexpr auto in(measure<U.dimension>) const requires (U.factor==1000) {
    return quantity<measure<U.dimension,U.spec>{},R>{v*1000, {}};
  }
  auto magnitude() const requires VectorRep<R> {return v.magnitude()*unit;}
  template<class T> constexpr bool operator==(quantity<U,T> b) const {return v==b.v;}
  constexpr bool operator<(quantity b) const {return v<b.v;}
  constexpr bool operator<=(quantity b) const {return v<=b.v;}
  constexpr bool operator>(quantity b) const {return v>b.v;}
  constexpr quantity operator+(quantity b) const {return {v+b.v,U};}
  constexpr quantity operator-(quantity b) const {return {v-b.v,U};}
};
template<class Q> concept Quantity = requires { Q::reference; Q::unit; typename Q::rep; };
template<class Q, auto Spec> concept QuantityOf = Quantity<Q> && Q::reference.spec==Spec.spec && Q::reference.dimension==Spec.dimension;
template<class R,long long D,kind K,int S>
  requires ((K>=offset && VectorRep<R>) || (K<offset && ScalarRep<R>))
constexpr auto operator*(R a,measure<D,K,S> u) {return quantity<measure<D,K,S>{},R>{a,u};}
template<auto U,class R,ScalarRep T> constexpr auto operator*(T a,quantity<U,R> b) {
  return (a*b.v)*U;
}
template<auto U,class R,ScalarRep T> constexpr auto operator/(quantity<U,R> a,T b) {
  return (a.v/b)*U;
}
template<auto U,class R,long long D> constexpr auto operator*(quantity<U,R> a,measure<D> b) {return a.v*(U*b);}
template<auto U,class R,long long D> constexpr auto operator/(quantity<U,R> a,measure<D> b) {return a.v*(U/b);}
template<auto U,auto V,class R,ScalarRep T> constexpr auto operator*(quantity<U,R> a,quantity<V,T> b) {
  return (a.v*b.v)*(U*V);
}
template<auto U,auto V,class R,ScalarRep T> constexpr auto operator/(quantity<U,R> a,quantity<V,T> b) {
  return (a.v/b.v)*(U/V);
}
inline auto sqrt(quantity<one,float> x) {return __builtin_sqrtf(x.v)*one;}
inline auto sqrt(quantity<si::metre*si::metre,float> x) {return __builtin_sqrtf(x.v)*si::metre;}

template<auto U,auto Origin,class R> struct quantity_point {
  using rep = R;
  static constexpr auto point_origin = Origin;
  quantity<U,R> q;
  constexpr quantity_point() = default;
  explicit constexpr quantity_point(quantity<U,R> x) : q(x) {}
  constexpr const quantity<U,R>& quantity_ref_from(decltype(Origin)) const & {return q;}
  constexpr auto operator-(quantity_point b) const {return q-b.q;}
  constexpr auto operator+(quantity<U,R> by) const {return quantity_point(q+by);}
};
template<class P> concept QuantityPoint = requires { P::point_origin; typename P::rep; };
template<class P,auto Spec> concept QuantityPointOf = QuantityPoint<P> && QuantityOf<decltype(P::q),Spec>;
}
