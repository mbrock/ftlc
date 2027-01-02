"""Exercise the compiler, platform linker and a single long-lived host."""
import os
from pathlib import Path
import select
import subprocess as sp
import sys
import tempfile

runtime = Path(__file__).resolve().parent
mac = sys.platform == 'darwin'
with tempfile.TemporaryDirectory() as name:
    out = Path(name).resolve()
    owner, source = out / 'owner.cc', out / 'focus.cc'
    exe = out / 'game'
    obj = exe if mac else out / 'game.o'
    args = [os.environ['FTLC'], '--live', '-O0', '-std=c++23', f'-I{runtime}', f'-DFTLC_LIVE_DIR="{out}"']
    if mac:
        sp.run(['cc', '-dynamiclib', '-O2', runtime / 'host.c', '-o', out / 'loader.dylib'], check=True)
        args.append(f'-DFTLC_LIVE_DYLIB="{out}/loader.dylib"')
    else:
        args.append('--native-object')
    owner.write_text('''#include "host.hh"
#include <cstdio>
#include <thread>
int shared = 6;
thread_local int local = 4;
int step(int);
int twin(int);
const char* title();
int twice(int n) { return n * 2; }
int checked(int n) { if (n < 0) throw 42; return n; }
int probe(int);
int row();
int entry(int);
int left(int n) { return step(n); }
int right(int n) { return twin(n); }
int main() {
    int (*callback)(int) = step;
    const char* saved = title();
    unsigned long prepared = 0;
    for (;;) {
        int cmd = getchar();
        if (cmd < 0 || cmd == 'q') return 0;
        if (cmd == 'p') prepared = ftl::live::prepare();
        if (cmd == 'c') ftl::live::commit(prepared);
        if (cmd == 'x') ftl::live::commit(prepared - 1);
        if (cmd == 's') { saved = title(); ++shared; local += 10; }
        if (cmd == 'v') {
            printf("%d %d %d\\n", row(), entry(0), entry(1));
            fflush(stdout);
            continue;
        }
        if (cmd == 'e') {
            try { printf("returned %d\\n", probe(4)); }
            catch (int error) { printf("caught %d\\n", error); }
            fflush(stdout);
            continue;
        }
        int worker = 0;
        std::thread thread([&] { worker = step(3); });
        thread.join();
        printf("%d %d %d %d %s %s\\n", left(3), right(3), callback(3), worker, title(), saved);
        fflush(stdout);
    }
}
''')
    original = '''consteval int offset(int n) { return n + 2; }
int row() { return __builtin_LINE(); }
int entry(int i) { constexpr int a[] = {offset(1), offset(4)}; return a[i]; }
extern int shared;
extern thread_local int local;
int twice(int);
int checked(int);
int probe(int n) { return checked(n); }
int unused(int n) { return n * 7; }
int step(int n) { return twice(n) + shared + local; }
struct Scale {
    int apply(int n) const {
        constexpr int bias = 0;
        auto scale = [n] { return twice(n) + bias; };
        return scale() + shared + local;
    }
};
int twin(int n) { return Scale{}.apply(n); }
const char* title() { return "old"; }
'''
    source.write_text(original)
    with sp.Popen([*args, owner, source, '-o', obj], stdin=sp.PIPE, stdout=sp.PIPE, text=True) as compiler:
        def request(command, expected=0):
            compiler.stdin.write(command + '\n')
            compiler.stdin.flush()
            result = compiler.stdout.readline().strip()
            assert result == f'result {expected}', (command, result)

        def update(text, number, expected=0):
            source.write_text(text)
            request('update', expected)
            if expected:
                return
            image = out / str(number)
            delta = Path(str(obj) + '.update')
            if mac:
                delta.rename(image)
            else:
                sp.run(['ld', '-shared', '-z', 'defs', delta, '-o', image], check=True)
            (out / 'next').symlink_to(image.name)
            (out / 'next').replace(out / 'current')

        assert compiler.stdout.readline() == 'ready\n'
        request('build')
        if not mac:
            sp.run(['cc', '-O2', obj, runtime / 'host.c', '-pthread', '-ldl', '-lm', '-o', exe], check=True)
        with sp.Popen([exe], stdin=sp.PIPE, stdout=sp.PIPE, text=True) as game:
            def turn(command, expected):
                game.stdin.write(command)
                game.stdin.flush()
                if not select.select([game.stdout], [], [], 5)[0]:
                    game.kill()
                    raise SystemExit('host stopped responding')
                line = game.stdout.readline().strip()
                assert line == expected, (command, line, expected, game.poll())

            turn('p', '16 16 16 16 old old')
            first = original.replace('twice(n)', 'unused(n)', 1).replace('"old"', '"live"')
            update(first, 1)
            turn('p', '16 16 16 16 old old')
            turn('x', '16 16 16 16 old old')
            turn('c', '31 16 31 31 live old')
            turn('s', '42 27 42 32 live live')
            update(first.replace('unused(n)', 'unknown(n)'), 2, 1)
            update(first + 'int different;\n', 3, 3)
            update(first.replace('return unused(n)', 'static int counter; return unused(n)'), 4, 3)
            turn('p', '42 27 42 32 live live')
            update(original.replace('twice(n)', 'n > 0 ? n + 30 : twice(n)', 1), 5)
            turn('p', '42 27 42 32 live live')
            update(original.replace('twice(n)', 'n > 0 ? n + 40 : twice(n)', 1), 6)
            turn('p', '42 27 42 32 live live')
            turn('x', '42 27 42 32 live live')
            turn('c', '43 27 43 43 old live')
            update(original, 7)
            turn('p', '43 27 43 43 old live')
            turn('c', '27 27 27 17 old live')
            turn('e', 'returned 4')
            # The caller of probe already has an exception edge. The caller
            # of step does not, so giving step the same edge must fail.
            update(original.replace('checked(n)', 'checked(-n)'), 8)
            turn('p', '27 27 27 17 old live')
            turn('c', '27 27 27 17 old live')
            turn('e', 'caught 42')
            update(original.replace('twice(n)', 'checked(-n)', 1), 9, 3)
            turn('e', 'caught 42')
            # Neither consumer changes tokens. One observes the new line
            # number, the other needs a new array image in the revision.
            turn('v', '2 3 6')
            update(original.replace('return n + 2;', '\nreturn n + 9;'), 10)
            turn('p', '27 27 27 17 old live')
            turn('c', '27 27 27 17 old live')
            turn('v', '3 10 13')
            update(original, 11)
            turn('p', '27 27 27 17 old live')
            turn('c', '27 27 27 17 old live')
            turn('v', '2 3 6')
            # A closure folds its enclosing method's constant. Keep its
            # capture layout compatible with objects already in the host.
            update(original.replace('bias = 0', 'bias = 8'), 12)
            turn('p', '27 27 27 17 old live')
            turn('c', '27 35 27 17 old live')
            update(original.replace('[n]', '[&n]'), 13, 3)
            turn('p', '27 35 27 17 old live')
            game.stdin.write('q')
            game.stdin.flush()
            assert game.wait(timeout=5) == 0
        compiler.stdin.close()
        assert compiler.wait(timeout=5) == 0
