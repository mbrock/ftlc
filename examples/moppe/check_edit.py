"""A warm edit must agree with a fresh compiler, including its relocations."""
import os
from pathlib import Path
import subprocess as sp
import sys

out = Path(sys.argv[1])
header, main, other = (out / name for name in ('scale.h', 'edit.cpp', 'other.c'))
warm, cold, exe = (out / name for name in ('warm.o', 'cold.o', 'edit'))
first = out / 'first.cpp'
(out / 'shared.h').write_text('''enum Kind { slight, exact };
struct Data { enum Kind kinds[2]; };
static inline enum Kind select_kind(struct Data* d) { return d->kinds[1]; }
''')
original = '''extern "C" {
#include "shared.h"
enum Kind pick(struct Data* d);
}
int before() {
    Data d{{slight, exact}};
    return select_kind(&d) == exact && pick(&d) == exact ? 42 : 0;
}
'''
first.write_text(original)
header.write_text('''#define SCALE(x) ((x) * 17)
#define TITLE "from header"
#define CHECK_LINE __LINE__
constexpr int first = __COUNTER__;
int before();
''')
other.write_text('''#include "shared.h"
#define SCALE(x) ((x) * 21)
enum Kind pick(struct Data* d) { return select_kind(d); }
const char* name(void) { return "from C"; }
static _Thread_local volatile int offset = 1;
__attribute__((noinline)) int times(int x) {
    switch (x + offset) {
        case 0: return 1; case 1: return 37; case 2: return 11;
        case 3: return SCALE(2); case 4: return 67; case 5: return 15;
        case 6: return 9; case 7: return 12; default: return -1;
    }
}
''')
prefix = '#include "scale.h"\n'
body = '''extern "C" const char* name();
extern "C" int times(int);
static_assert(__COUNTER__ == first + 1);
static_assert(CHECK_LINE == 5);
static_assert(__INCLUDE_LEVEL__ == 0);
int main() {
    if (TITLE[5] != 'h' || name()[5] != 'C' || before() != 42) return 1;
    return SCALE(3) + times(2) != 93;
}
'''
main.write_text(prefix + body)
mac = sys.platform == 'darwin' or '--cross-mac' in sys.argv
args = [os.environ['FTLC'], '-std=c++23', '-O3' if '-O3' in sys.argv else '-O0', other, first, main]
if '--c-first' in sys.argv:
    args.insert(1, '--c-first')
if mac:
    # Mach-O's signature uses the basename of the executable.
    warm = exe
    cold = out / 'clean' / exe.name
    cold.parent.mkdir(exist_ok=True)
else:
    args.insert(1, '--native-object')
with sp.Popen([*args, '--edit', '-o', warm], stdin=sp.PIPE, stdout=sp.PIPE, text=True) as session:
    def expect(line):
        actual = session.stdout.readline().strip()
        if actual != line:
            raise SystemExit(f'expected {line!r}, got {actual!r}')

    def request(text, status, command='check'):
        main.write_text(text)
        session.stdin.write(command + '\n')
        session.stdin.flush()
        expect(f'result {status}')

    expect('ready')
    request(prefix + body.replace('times(2)', 'missing()'), 1, 'build')
    for edit in (body, body.replace('return SCALE(3)', 'const char* s = "two";\n    return SCALE(s[0] - 113)'),
                 body.replace('times(2) != 93', 'times(3) != 118'),
                 body.replace('return SCALE(3)', '#if defined(TITLE)\n    return SCALE(3)') + '#else\n#error bad\n#endif\n'):
        request(prefix + edit, 0, 'build')
        sp.run([*args, '-o', cold], check=True)
        if warm.read_bytes() != cold.read_bytes():
            raise SystemExit('warm edit differs from clean build')
        if not mac:
            sp.run(['cc', warm, '-lm', '-o', exe], check=True)
        if '--cross-mac' not in sys.argv:
            sp.run([exe], check=True)
        request(prefix + edit.replace('+ times(', '+ missing('), 1)
    request(prefix + body, 0)
    request('#include "different.h"\n' + body, 3)
    request(prefix + '#define SCALE(x) 0\n' + body, 3)
    request(prefix + '#include "different.h"\n' + body, 3)
    request(prefix + body, 0)
    first.write_text('int before() { return 43; }\n')
    request(prefix + body, 3, 'build')
    first.write_text(original)
    header.write_text(header.read_text().replace('17', '19'))
    request(prefix + body, 3, 'build')
    session.stdin.write('quit\n')
    session.stdin.flush()
    if session.wait() != 0:
        raise SystemExit('edit session failed')

header.write_text('#pragma pack(push, 1)\n')
main.write_text(prefix + 'struct Data { char x; int y; }; static_assert(sizeof(Data) == 5);\n')
check = [os.environ['FTLC'], '-std=c++23', '-fsyntax-only', main]
sp.run(check, check=True)
packed = sp.run([*check, '--edit'], input='check\nquit\n', text=True, stdout=sp.PIPE)
if packed.returncode != 3 and packed.stdout != 'ready\nresult 3\n':
    raise SystemExit('a header that leaves packing active must request a clean build')
