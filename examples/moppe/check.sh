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
EOF
cat > "$tmp/callback.h" <<'EOF'
enum Codec { raw, compressed };
struct View { long size, offset; };
struct Decoder { int (*add)(enum Codec, struct View); };
void init(struct Decoder*);
EOF
cat > "$tmp/callback.c" <<'EOF'
#include "callback.h"
static int add(enum Codec codec, struct View src) { return codec + src.size - src.offset; }
void init(struct Decoder* d) { d->add = &add; }
EOF
cat > "$tmp/main.cpp" <<'EOF'
#include <array>
#include <cstdlib>
#include <iterator>
#include <string_view>
#include <thread>
extern "C" {
#include "callback.h"
using Fn = double (*)(long,long,long,long,long,long,long,double);
Fn load();
}
using V = float __attribute__((ext_vector_type(3)));
static_assert(sizeof(V) == 16 && alignof(V) == 16);
struct Tag {};
template<unsigned long I> int get(int) { return 1; }
template<auto X> int get(int) { return 2; }
template<class T> consteval std::string_view name() { return __PRETTY_FUNCTION__; }
static_assert(name<Tag>().starts_with("consteval std::string_view name() [with T = Tag"));
using Reverse = std::array<int, 3>::reverse_iterator;
static_assert(std::random_access_iterator<Reverse>);
thread_local int value = 17;
int main() {
    std::array<int, 3> values{2, 4, 9};
    Reverse r = values.rbegin();
    if (r[1] != 4 || r.base() != values.end()) return 6;
    if (get<Tag{}>(2) != 2) return 1;
    V a{1,2,3}, b{2,3,5}, c = a + b * 2.f;
    if (c[0] != 5 || c[1] != 8 || c[2] != 13) return 2;
    if (load()(1,2,3,4,5,6,7,0.5) != 7654321.5) return 3;
    Decoder d{};
    init(&d);
    if (d.add(compressed, View{42, 6}) != 37) return 4;
    value = 103;
    int seen = 0;
    std::thread worker([&] { seen = value; value = 8; });
    worker.join();
    if (seen != 17 || value != 103) return 5;
    const char* env = std::getenv("FTLC_TEST_ENV");
    return !env || std::string_view(env) != "present";
}
EOF
for opt in -O0 -O3; do
    "$FTLC" --native-object -std=c++23 "$opt" "$tmp/main.cpp" "$tmp/callback.c" -o "$tmp/game.o"
    cc "$tmp/game.o" "$tmp/host.c" -pthread -lm -o "$tmp/game"
    FTLC_TEST_ENV=present "$tmp/game"
done

# Span several parser work ranges. Exercise shared template syntax, left
# associativity, precedence, parameter packs and an if with an initializer.
cat > "$tmp/bodies.cpp" <<'EOF'
struct Point { int x, y; };
void noop() {}
template<class T> constexpr T constant() { return 37; }
static_assert(constant<int>() == 37 && constant<bool>() && constant<long>() == 37);
bool truth() { return true; }
template<class T> constexpr T calc(T a, T b) { return a - b * 2 - 1; }
static_assert(calc(17, 3) == 10 && calc(23L, 4L) == 14);
int sum(int a, int b) { return a + b; }
template<class... T> int forward_sum(T... args) { return sum(args...); }
EOF
for i in {1..600}; do
    echo "int f$i(Point p) { return p.x - p.y * 2 + $i; }"
done >> "$tmp/bodies.cpp"
cat >> "$tmp/bodies.cpp" <<'EOF'
int main() {
    noop();
    if (!truth()) return 2;
    Point p{13, 4};
    if (int x = forward_sum(f1(p), f600(p)); x != 611) return 1;
    return f311(p) != 316;
}
EOF
for jobs in 1 8; do
    FTLC_NOCACHE=1 FTLC_MIN_PARALLEL_WORK=0 "$FTLC" -std=c++23 -O3 -j"$jobs" "$tmp/bodies.cpp" -o "$tmp/bodies$jobs"
    "$tmp/bodies$jobs"
done
cmp "$tmp/bodies1" "$tmp/bodies8"
