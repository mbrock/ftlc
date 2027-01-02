"""Isolate the builtin from header selection, C++ overloads and codegen."""
import os
from pathlib import Path
from random import Random
from statistics import median
import subprocess
from time import perf_counter

os.sched_setaffinity(0, {2})
compiler = '../native061/build/stage1'
source = Path('../powers.cc')
rng = Random(341)
with source.open('w') as out:
    print('#ifdef PORTABLE\n#include <portable.hh>\n#endif', file=out)
    print('#include <units.hpp>\nusing namespace ftl::units;', file=out)
    for i in range(512):
        a, b = [[rng.randrange(-4, 5) for _ in range(7)] for _ in range(2)]
        op = '*' if i % 2 else '/'
        powers = [x+y if op == '*' else x-y for x,y in zip(a,b)]
        left, right, result = [int.from_bytes(bytes(x & 255 for x in v), 'little')
                               for v in (a, b, powers)]
        print(f'static_assert(__is_same(decltype(measure<{left}>{{}} {op} '
              f'measure<{right}>{{}}), measure<{result}>));', file=out)

times = {'builtin': [], 'portable': []}
for i in range(16):
    for variant in rng.sample(list(times), 2):
        args = ['-DPORTABLE'] if variant == 'portable' else []
        start = perf_counter()
        subprocess.run([compiler, '-std=c++23', '-fsyntax-only',
                        '-I../native061/examples/units/overlay',
                        '-I../native061/src/rt/prelude', *args, source], check=True)
        if i:
            times[variant].append((perf_counter()-start)*1000)
for variant, samples in times.items():
    print(variant, round(median(samples), 2), 'ms')
