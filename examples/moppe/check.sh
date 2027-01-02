#!/usr/bin/env bash
# Small compiler regressions that don't require the game, its assets or Vulkan.
set -euo pipefail
: "${FTLC:?path to the compiler}"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/host.c" <<'EOF'
static double sum(long a, long b, long c, long d, long e, long f, long g, double h) {
    return a + 10*b + 100*c + 1000*d + 10000*e + 100000*f + 1000000*g + h;
}
__typeof__(&sum) load(void) { return sum; }
// A system library such as SDL needs a callable address, not FTLC's ID.
int run_host(int n, int (*cb)(int)) { return cb ? cb(n) : -1; }
EOF
cat > "$tmp/callback.h" <<'EOF'
enum Codec { raw, compressed };
#define INITIAL_VALUE 17
struct View { long size, offset; };
struct Decoder { int (*add)(enum Codec, struct View); };
void init(struct Decoder*);
int (*round_trip(int (*cb)(int)))(int);
EOF
cat > "$tmp/callback.c" <<'EOF'
#include "callback.h"
static int add(enum Codec codec, struct View src) { return codec + src.size - src.offset; }
void init(struct Decoder* d) { d->add = &add; }
int (*round_trip(int (*cb)(int)))(int) { return cb; }
EOF
cat > "$tmp/main.cpp" <<'EOF'
#include <array>
#include <cstdlib>
#include <iterator>
#include <string_view>
#include <thread>
#include <type_traits>
extern "C" {
#include "callback.h"
using Fn = double (*)(long,long,long,long,long,long,long,double);
Fn load();
int run_host(int, int (*)(int));
}
int plus_two(int n) { return n + 2; }
using V = float __attribute__((ext_vector_type(3)));
static_assert(sizeof(V) == 16 && alignof(V) == 16);
// The reference into the first by-value argument survives the second call,
// even after inlining removes the call that owned both copies.
struct Direction { V v; };
__attribute__((noinline)) const V& coords(const Direction& a) { return a.v; }
__attribute__((noinline)) float height(Direction b) { return b.v[1]; }
__attribute__((always_inline)) float mix(Direction a, Direction b) {
    const V& held = coords(a);
    float scale = height(b);
    return (held * scale)[0];
}
struct Tag {};
template<unsigned long I> int get(int) { return 1; }
template<auto X> int get(int) { return 2; }
template<class T> consteval std::string_view name() { return __PRETTY_FUNCTION__; }
static_assert(name<Tag>().starts_with("consteval std::string_view name() [with T = Tag"));
using Reverse = std::array<int, 3>::reverse_iterator;
static_assert(std::random_access_iterator<Reverse>);
// A private copy blocks a fallback, but not a public move.
struct PrivateCopy {
private:
    PrivateCopy(const PrivateCopy&) = default;
    PrivateCopy& operator=(const PrivateCopy&) = default;
};
struct MoveOnly {
    MoveOnly(const MoveOnly&) = delete;
    MoveOnly& operator=(const MoveOnly&) = delete;
    MoveOnly(MoveOnly&&) = default;
    MoveOnly& operator=(MoveOnly&&) = default;
};
template<class T> struct Box { T value; };
static_assert(!std::is_move_constructible_v<Box<PrivateCopy>>);
static_assert(!std::is_move_assignable_v<Box<PrivateCopy>>);
static_assert(std::is_move_constructible_v<Box<MoveOnly>>);
static_assert(std::is_move_assignable_v<Box<MoveOnly>>);
// Symbolic constants are often empty hierarchies, but empty does not
// imply a trivial or even usable constructor.
struct Unit {};
struct Metre : Unit {};
struct NoDefault { NoDefault() = delete; };
struct InvalidUnit : NoDefault {};
struct WithBody { constexpr WithBody() {} };
struct WithField { [[no_unique_address]] WithBody value; };
static_assert(__is_trivially_constructible(Metre, const Metre&));
static_assert(!__is_trivially_constructible(NoDefault));
static_assert(!__is_trivially_constructible(InvalidUnit));
static_assert(!__is_trivially_constructible(WithField));
constexpr Metre metre{};
template<auto U> struct Symbol {};
static_assert(std::is_same_v<Symbol<Metre{}>, Symbol<metre>>);
static_assert(!std::is_same_v<Symbol<Unit{}>, Symbol<metre>>);
thread_local int value = INITIAL_VALUE;
int main() {
    std::array<int, 3> values{2, 4, 9};
    Reverse r = values.rbegin();
    if (r[1] != 4 || r.base() != values.end()) return 6;
    if (get<Tag{}>(2) != 2) return 1;
    V a{1,2,3}, b{2,3,5}, c = a + b * 2.f;
    if (c[0] != 5 || c[1] != 8 || c[2] != 13) return 2;
    Direction from{{2, 3, 4}}, to{{5, 7, 9}};
    if (mix(from, to) != 14) return 7;
    if (load()(1,2,3,4,5,6,7,0.5) != 7654321.5) return 3;
    if (round_trip(plus_two) != plus_two) return 8;
    if (run_host(7, plus_two) != 9 || run_host(7, nullptr) != -1) return 9;
    Decoder d{};
    init(&d);
    if (d.add(compressed, View{42, 6}) != 37) return 4;
    value = 103;
    int seen = 0;
    std::thread worker([&] { seen = value; value = 8; });
    worker.join();
    if (seen != INITIAL_VALUE || value != 103) return 5;
    const char* env = std::getenv("FTLC_TEST_ENV");
    return !env || std::string_view(env) != "present";
}
EOF
for opt in -O0 -O3; do
    "$FTLC" --native-object -std=c++23 "$opt" "$tmp/main.cpp" "$tmp/callback.c" -o "$tmp/game.o"
    cc "$tmp/game.o" "$tmp/host.c" -pthread -lm -o "$tmp/game"
    FTLC_TEST_ENV=present "$tmp/game"
done

# Replaying an entire ELF object and reusing functions after a header edit
# must both preserve callback, thread startup and TLS relocations.
(
    export FTLC_CACHE_DIR="$tmp/cache" FTLC_NOCACHE=0
    args=(--native-object -std=c++23 -O3 "$tmp/main.cpp" "$tmp/callback.c")
    "$FTLC" --cache "${args[@]}" -o "$tmp/cached.o"
    rm "$tmp/cached.o"
    "$FTLC" --cache "${args[@]}" -o "$tmp/cached.o"
    cmp "$tmp/game.o" "$tmp/cached.o"
    test ! -x "$tmp/cached.o"
    sed -i 's/INITIAL_VALUE 17/INITIAL_VALUE 23/' "$tmp/callback.h"
    "$FTLC" --cache "${args[@]}" -o "$tmp/cached.o"
    "$FTLC" --cache=off "${args[@]}" -o "$tmp/fresh.o"
    ! cmp -s "$tmp/game.o" "$tmp/fresh.o" || exit 1
    cmp "$tmp/fresh.o" "$tmp/cached.o"
    cc "$tmp/cached.o" "$tmp/host.c" -pthread -lm -o "$tmp/game"
    FTLC_TEST_ENV=present "$tmp/game"
)

example=$(dirname "$(realpath "$0")")
for opt in -O0 -O3; do
    for order in '' --c-first; do
        python3 "$example/check_edit.py" "$tmp" "$opt" "$order" 2>"$tmp/edit.log" || { cat "$tmp/edit.log" >&2; exit 1; }
        grep -q 'edit.cpp:10:.*error:.*missing' "$tmp/edit.log"
    done
done
cat > "$tmp/native.cpp" <<'EOF'
#include <mp-units/framework.h>
using namespace mp_units;
using namespace mp_units::si::unit_symbols;
QUANTITY_SPEC(slope, dimensionless, subkind);
QUANTITY_SPEC(chance, dimensionless, subkind);
template<class A, class B> concept Adds = requires(A a, B b) { a+b; };
static_assert(!Adds<quantity<slope[one]>, quantity<chance[one]>>);
static_assert(!Adds<quantity<m>, quantity<s>>);
static_assert((1*km + 1*m).numerical_value_in(m) == 1001);
static_assert(pow<1,2>(m) * pow<1,2>(m) == m);
static_assert((m/s)*(s/m) == one);
static_assert(__builtin_ftl_dimension(0, 1LL<<54, -1) == 63LL<<54);
static_assert(__builtin_ftl_dimension(31, 63, 1) == 30);
EOF
"$FTLC" -std=c++23 -fsyntax-only -I"$example/include" "$tmp/native.cpp"
echo 'constexpr auto invalid = __builtin_ftl_dimension(31, 1, 1);' > "$tmp/overflow.cpp"
if "$FTLC" -std=c++23 -fsyntax-only "$tmp/overflow.cpp" 2>"$tmp/err"; then
    echo 'overflow in one dimension must not carry into the next' >&2
    exit 1
fi
grep -q 'dimension exponent out of range' "$tmp/err"

if [[ -n ${UNITS:-} ]]; then
    cat > "$tmp/algebra.cpp" <<'EOF'
#include <mp-units/systems/isq/space_and_time.h>
#include <mp-units/systems/si.h>
#include <type_traits>
using namespace mp_units;
using namespace mp_units::si::unit_symbols;
template<auto A, auto B> constexpr bool same = std::is_same_v<decltype(A), decltype(B)>;
static_assert(same<(m / s) * s, m>);
static_assert(same<(m / s) * (s / m), one>);
static_assert(same<square(m) * m, cubic(m)>);
static_assert(same<cubic(m) / square(m), m>);
static_assert(same<m / cubic(m), inverse(square(m))>);
static_assert(same<(m * s) / (s * kg), m / kg>);
static_assert(!same<m / km, one>);
static_assert(same<sqrt(m) * sqrt(m), m>);
static_assert(same<(isq::height / isq::duration) * isq::duration, isq::height>);
static_assert(!same<(isq::height * isq::duration) / (isq::length * isq::duration), dimensionless>);
EOF
    for verify in 0 1; do
        FTLC_VERIFY_MEMO=$verify "$FTLC" -std=c++23 -fsyntax-only -I"$UNITS"/src/{core,systems,utility}/include "$tmp/algebra.cpp"
    done
fi
