"""Run a shared-header regression or benchmark N callers in one live host."""
import os
from pathlib import Path
import re
import select
from statistics import median
import subprocess as sp
import sys
import tempfile
from time import perf_counter

here = Path(__file__).resolve().parent
mac = sys.platform == 'darwin'
project = '--project' in sys.argv
if project:
    sys.argv.remove('--project')
count = int(sys.argv[1]) if len(sys.argv) > 1 else 4
rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 1
assert 2 <= count <= 10000 and rounds > 0
original = '''#pragma once
inline constexpr int capacity = 6;
constexpr int adjust(int x) { return x+capacity; }
constexpr int residue(int x) { return adjust(x)%5; }
consteval int colour(int x) { return x+4; }
consteval int shade(int x) { return x+7; }
consteval int outer(int x) { return shade(x)%10; }
constexpr int probe(int x) { return 1%x; }
constexpr int width(int x) { return x+2; }
struct Data { char bytes[width(3)]; };
inline int before() { return __COUNTER__; }
constexpr int numbered(int x) { return x+__COUNTER__; }
inline int gap() { return __COUNTER__-before(); }
template<class T> T amplify(T x) { return x*3; }
template<class T> struct Channel { T read(T x) const { return x+5; } };
inline int threshold(int x=9) { return x+1; }
namespace base { inline int gain(double x) { return int(x)+11; } }
namespace exact { inline int gain(int x) { return x*4; } }
namespace ambiguous { inline int gain(long x) { return int(x); } }
using base::gain;
struct Pair { int first, second; };
'''
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp).resolve()
    header, a, b = (out / name for name in ('shared.hh', 'a.cc', 'b.cc'))
    header.write_text(original)
    callers = [f'int f{i}() {{ constexpr int v=colour(7); return v+{i}; }}\n' for i in range(count)]
    a.write_text('''#include "shared.hh"
struct Scale { float v; constexpr Scale(float x) : v(2*x+1) {} };
int scale(int n) { constexpr Scale s(1.5f); return int(s.v*n); }
int left() { const int limit=capacity; return limit+2; }
int nested() { constexpr int v=outer(5); return v; }
int folded() { constexpr int v=shade(5); return (v*3+4)%10; }
int test() { return __builtin_constant_p(probe(0)); }
int whole() { return Channel<int>{}.read(amplify(7)); }
int implicit_arg() { return threshold(); }
int integral() { return gain(8); }
''' + ''.join(callers[::2]))
    b.write_text('''#include "shared.hh"
#include "host.hh"
#include <cstdio>
int left(); int nested(); int folded(); int test();
int scale(int);
int whole(); int implicit_arg(); int integral();
int fraction() { return int(Channel<float>{}.read(amplify(2.5f))); }
int explicit_arg() { return threshold(13); }
int real() { return gain(1.5); }
template<class T> int mixed(T n) { return int(T(2.5f)*n); }
int tune(int n) { return int(n*2.5f) + int(n*-0.f); }
int right() { constexpr int v=residue(1); return v*3; }
''' + ''.join(callers[1::2]) + ''.join(f'int f{i}();\n' for i in range(0, count, 2)) + '''
int main() {
    int turns = 0;
    while (getchar() != EOF) {
        ftl::live::poll();
        printf("%d %d %d %d %d %d %d", ++turns, left(), right(), nested(), folded(), test(), gap());
        printf(" %d %d", scale(7), tune(11));
        printf(" %d %d %d %d %d %d %d", whole(), fraction(), implicit_arg(), explicit_arg(), integral(), real(), exact::gain(6));
        printf(" %d", mixed(7)+mixed(7.f));
''' + ''.join(f'        printf(" %d", f{i}());\n' for i in range(count)) + '''
        puts(""); fflush(stdout);
    }
}
''')
    host = out / 'host'
    obj = host if mac else out / 'host.o'
    mode = f'--live-project={out}' if project else f'--live-header={header}'
    args = [os.environ['FTLC'], mode, '-std=c++23', '-O0',
            f'-DFTLC_LIVE_DIR="{out}"', f'-I{here}', a, b, '-o', obj]
    if mac:
        sp.run(['cc', '-dynamiclib', here / 'host.c', '-o', out / 'loader.dylib'], check=True)
        args.append(f'-DFTLC_LIVE_DYLIB="{out}/loader.dylib"')
    else:
        args.append('--native-object')
    log = out / 'log'
    with log.open('w') as err, sp.Popen(args, stdin=sp.PIPE, stdout=sp.PIPE, stderr=err, text=True) as cc:
        def request(command, status=0):
            offset = log.stat().st_size
            start = perf_counter()
            cc.stdin.write(command + '\n')
            cc.stdin.flush()
            result = cc.stdout.readline().strip()
            elapsed = (perf_counter() - start) * 1000
            notes = log.read_bytes()[offset:].decode()
            assert result == f'result {status}', (result, status, notes)
            return elapsed, notes

        assert cc.stdout.readline() == 'ready\n', log.read_text()
        request('build')
        if project:
            paths = Path(str(obj) + '.inputs').read_bytes().split(b'\0')
            assert set(paths) == {os.fsencode(a), os.fsencode(b), os.fsencode(header), b''}, paths
        if not mac:
            sp.run(['cc', obj, here / 'host.c', '-pthread', '-ldl', '-lm', '-o', host], check=True)
        with sp.Popen([host], stdin=sp.PIPE, stdout=sp.PIPE, stderr=err, text=True) as game:
            revision = 0

            def turn(value=11, left=8, right=6, nested=2, folded=0, probe=0, gap=2, scale=28, tune=27,
                     whole=26, fraction=12, implicit=10, integral=19, mixed=31):
                game.stdin.write('.')
                game.stdin.flush()
                assert select.select([game.stdout], [], [], 5)[0], 'host stopped responding'
                got = list(map(int, game.stdout.readline().split()))
                expected = [revision+1, left, right, nested, folded, probe, gap, scale, tune,
                            whole, fraction, implicit, 14, integral, 12, 24, mixed, *range(value, value+count)]
                assert got == expected, (got[:20], expected[:20], log.read_text()[-1000:])

            def update(old, new, lowered=None, status=0, suffix='', retained=False):
                global revision
                revision += 1
                header.write_text(original.replace(old, new) + suffix)
                elapsed, notes = request('update', status)
                if status:
                    return
                if retained:
                    assert 'retained typed program' in notes, notes
                if lowered is not None:
                    assert re.search(rf'\b{lowered} functions? lowered', notes), notes
                image, delta = out / str(revision), Path(str(obj) + '.update')
                if mac:
                    delta.rename(image)
                else:
                    sp.run(['ld', '-shared', '-z', 'defs', delta, '-o', image], check=True)
                (out / 'next').symlink_to(image.name)
                (out / 'next').replace(out / 'current')
                return elapsed

            turn()
            samples = {'equivalent': [], 'changed': [], 'undo': [], 'reparse': []}
            for i in range(rounds):
                # The control makes the same change outside the retained
                # spans too. Only the frontend work differs from 'changed'.
                for case, expr, lowered, result in [('equivalent', 'x+2+2', 0, 11), ('changed', 'x+5', count, 12),
                                                     ('undo', 'x+4', 0, 11), ('reparse', 'x+5', count, 12)]:
                    start = perf_counter()
                    elapsed = update('x+4', expr, lowered, suffix=f'// recheck {i}\n' if case == 'reparse' else '')
                    turn(result)
                    samples[case].append((elapsed, (perf_counter() - start) * 1000))
            update('x+7', 'x+17', 0)  # Both modulo results are unchanged.
            turn()
            update('x+7', 'x+18', 2)
            turn(nested=3, folded=3)
            update('capacity = 6', 'capacity = 11', 1)  # Only the direct reader changes.
            turn(left=13)
            update('capacity = 6', 'capacity = 5+4', 2)
            turn(left=11, right=0)
            update('x+4', 'x+missing', status=1)
            turn(left=11, right=0)
            update('x+2', 'x+3', status=3)  # An array bound escaped into a type.
            turn(left=11, right=0)
            update('1%x', 'x+1', 1)  # The previously failed probe now succeeds.
            turn(probe=1)
            # Both existing specializations, including the one in the other file.
            update('return x*3;', 'return x*6;', 2)
            turn(whole=47, fraction=20)
            update('return x+5;', 'return x+8;', 2)
            turn(whole=29, fraction=15)
            update('int x=9', 'int x=2', 1)  # The explicit call keeps its argument.
            turn(implicit=3)
            # Only the integer call selects the newly visible overload.
            update('using base::gain;', 'using base::gain; using exact::gain;', 1)
            turn(integral=32)
            update('using base::gain;', 'using base::gain; using ambiguous::gain;', status=1)
            turn(integral=32)
            update('first, second', 'second, first', status=3)  # Same byte count, different layout.
            turn(integral=32)
            update('x+4', 'x+4', 0)
            turn()
            if project:
                first, second = a.read_text(), b.read_text()
                # The int specialization folded the float away before execution.
                b.write_text(second.replace('T(2.5f)', 'T(4.5f)'))
                update('x+4', 'x+4', 2)
                turn(mixed=59)
                # Keep the new branch and the default argument while tuning
                # its new literal. The checkpoint must remember both users.
                branch = second.replace('return int(n*2.5f)', 'if(n>10) ++n; return int(n*1.25f)')
                b.write_text(branch)
                update('int x=9', 'int x=2', 2)
                turn(tune=15, implicit=3)
                b.write_text(branch.replace('1.25f', 'missing'))
                update('int x=9', 'int x=2', status=1)
                turn(tune=15, implicit=3)
                b.write_text(branch.replace('1.25f', '2.75f'))
                update('int x=9', 'int x=2', 2, retained=True)
                turn(tune=33, implicit=3)
                b.write_text(second)
                update('x+4', 'x+4', 0, retained=True)
                turn()
                b.write_text(branch)
                update('int x=9', 'int x=2', 2, retained=True)
                turn(tune=15, implicit=3)
                # A partial undo must keep the other file's change, even
                # after a compile error and a rejected layout change.
                a.write_text(first.replace('1.5f', '2.25f'))
                b.write_text(second.replace('n*2.5f', 'n*.75f').replace('-0.f', '-1.5f'))
                update('capacity = 6', 'capacity = 9', 4, retained=True)
                turn(left=11, right=0, scale=38, tune=-8)
                b.write_text(second.replace('n*2.5f', 'n*missing'))
                update('x+4', 'x+5', status=1)
                turn(left=11, right=0, scale=38, tune=-8)
                b.write_text(second)
                update('x+2', 'x+3', status=3)
                turn(left=11, right=0, scale=38, tune=-8)
                update('x+4', 'x+4', 1, retained=True)
                turn(scale=38)
                a.write_text(first)
                update('x+4', 'x+4', 0, retained=True)
                turn()
            update('x+__COUNTER__', 'x+1')  # Affects the following function too.
            turn(gap=1)
            a.write_text(a.read_text() + '\nint unrelated;\n')
            update('x+4', 'x+8', status=3)
            turn(gap=1)
            game.stdin.close()
            assert game.wait(timeout=5) == 0
        cc.stdin.close()
        assert cc.wait(timeout=5) == 0
    print(f'{count} callers, {rounds} rounds, medians (ms)')
    for case, times in samples.items():
        compile_ms, turn_ms = map(median, zip(*times))
        print(f'{case:12} compiler {compile_ms:6.2f}    write to verified host reply {turn_ms:6.2f}')
