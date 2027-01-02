#!/usr/bin/env python3
"""Build the Linux game without patching the checkout. Run from Moppe's root."""
import os
from pathlib import Path
import re
import select
import shlex
import shutil
import subprocess as sp
import sys
import time

root = Path.cwd()
example = Path(__file__).resolve().parent
fork = example.parents[1]
build = Path(sys.argv[1]).resolve()
out = build / 'ftlc-linux'
out.mkdir(exist_ok=True)
target = 'moppe'
if sys.argv[2:3] == ['--world']:
    target = 'moppe-world'
    del sys.argv[2]
elif sys.argv[2:3] == ['--tests']:
    target = 'moppe-tests'
    del sys.argv[2]
compiler = Path(os.environ.get('FTLC', fork / 'build/ftlc')).resolve()
headers = Path(os.environ['HEADERS']).resolve()
focus = None
if sys.argv[2:3] == ['--edit']:
    focus = Path(sys.argv[3]).resolve().relative_to(root)
    del sys.argv[2:4]


def prepare():
    sp.run(['ninja', '-C', build, 'moppe-snapshot-build', 'moppe_nhal_world_spirv',
            'moppe_nhal_orogeny_spirv', 'moppe_site_shaders'], check=True)
    commands = sp.check_output(['ninja', '-C', build, '-t', 'commands', target], text=True)
    sources = []
    for line in commands.splitlines():
        # Like the CMake build without jwt-cpp, use Freja's offline implementation.
        if ' -c ' not in line or re.search(r'CMakeFiles/moppe-(nxt-net|login)\.dir/', line):
            continue
        source = Path(shlex.split(line.rsplit(' -c ', 1)[1])[-1])
        if source.parent.name == 'Unity':
            sources.extend(map(Path, re.findall(r'^#include "(.*)"', source.read_text(), re.M)))
        elif source.suffix in ('.cc', '.cpp', '.c'):
            sources.append(source)

    patch = example / 'moppe.patch'
    patched = [Path(name) for name in re.findall(r'^--- a/(.*)$', patch.read_text(), re.M)]
    for name in patched:
        (out / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(name, out / name)
    sp.run(['patch', '-fs', '-p1', '-i', patch], cwd=out, check=True)
    sources = [p.relative_to(root) for p in sources]
    sources = [out / p if p in patched else p for p in sources]
    if target == 'moppe-world':
        sources.append(Path('moppe/tools/world_fingerprint.cc'))
    elif target == 'moppe-tests':
        # This test relies on another file in its CMake unity batch for meters_t.
        tree = Path('tests/render/tree_archetypes_test.cc')
        (out / tree).parent.mkdir(parents=True, exist_ok=True)
        (out / tree).write_text('#include <moppe/gfx/math.hh>\n' + tree.read_text())
        sources[sources.index(tree)] = out / tree
    if focus:
        if focus not in sources or focus.suffix not in ('.cc', '.cpp'):
            sys.exit('--edit needs a C++ source in this target without a compatibility patch')
        sources.remove(focus)
        sources.append(focus)
    return sources


includes = ['.', headers, 'nxt/src', 'third_party/box3d/src', 'third_party/box3d/include',
            'third_party/nanoarrow', 'third_party/zstd', build / 'capture', build / 'nhal-orogeny',
            build / 'nhal-world', build / 'site-shaders']
if 'UNITS' in os.environ:
    includes.extend(Path(os.environ['UNITS']) / 'src' / part / 'include'
                    for part in ('core', 'systems', 'utility'))
else:
    includes.append(example / 'include')
flags = ['-std=c++23', '-O0' if focus else '-O3', '-ffp-contract=off', '-DNDEBUG', '-DBOX3D_DOUBLE_PRECISION',
         '-DNANOARROW_IPC_WITH_ZSTD', '-DCORE_MATH_IGNORE_FLAGS', '-DNXT_RT_ENABLE_TRACE=0',
         f'-DMOPPE_SOURCE_DIR="{root}"', *(f'-I{i}' for i in includes)]
if target != 'moppe-world':
    flags.append('-DMOPPE_GPU_EVOLUTION')
if target == 'moppe-tests':
    flags.append(f'-DMOPPE_TEST_SOURCE_DIR="{root}"')
flags.extend(sys.argv[2:])
obj = out / (target + '.o')


def link(start, prepared):
    compiled = time.perf_counter()
    sp.run(['cc', obj, '-lSDL3', '-lvulkan', '-lm', '-pthread', '-o', out / (target + '-ftlc')], check=True)
    end = time.perf_counter()
    print(f'prepare {prepared-start:.3f}s, compile {compiled-prepared:.3f}s, '
          f'link {end-compiled:.3f}s, total {end-start:.3f}s', flush=True)


def commands():
    if not sys.stdin.isatty():
        for line in sys.stdin:
            yield line.strip()
        return
    print(f'Checking {focus} on save. Type build, check or quit.', flush=True)
    last = None
    while True:
        try:
            text = focus.read_bytes()
        except FileNotFoundError:  # An editor may replace the file on save.
            text = last
        if text != last:
            last = text
            yield 'check'
        if select.select([sys.stdin], [], [], .05)[0]:
            line = sys.stdin.readline()
            if not line:
                return
            yield line.strip()


start = time.perf_counter()
sources = prepare()
if not focus:
    print(f'Compiling {len(sources)} sources', flush=True)
    prepared = time.perf_counter()
    result = sp.run([compiler, '--native-object', *flags, *sources, '-o', obj])
    if result.returncode:
        sys.exit(result.returncode)
    link(start, prepared)
    sys.exit(0)

# A check only needs the focused file's own headers. Load the full program
# lazily on the first build, then keep each checkpoint for subsequent edits.
sessions = {}
status = 0
try:
    for command in commands():
        if command == 'quit':
            break
        start = time.perf_counter()
        if command == 'build':
            sources = prepare()  # Refresh generated inputs and the Ninja source list.
            args = [compiler, '--native-object', *flags, *sources, '-o', obj]
        elif command == 'check':
            args = [compiler, '-fsyntax-only', *flags, focus]
        else:
            print('Expected check, build or quit.', file=sys.stderr)
            continue
        prepared = time.perf_counter()
        warm = [compiler, '--edit', *args[1:]]
        p = sessions.get(command)
        if p and p.args != warm:
            p.stdin.close()
            p.wait()
            p = None
        if not p:
            p = sp.Popen(warm, stdin=sp.PIPE, stdout=sp.PIPE, text=True)
            sessions[command] = p
            if p.stdout.readline() != 'ready\n':
                p.stdin.close()
                status = p.wait() or 1
                del sessions[command]
                p = None
        if p:
            p.stdin.write(command + '\n')
            p.stdin.flush()
            reply = p.stdout.readline().split()
            if len(reply) != 2 or reply[0] != 'result':
                sys.exit('FTLC edit session stopped')
            status = int(reply[1])
        if status == 3:
            # The include plan, another source, or a program-wide setting changed.
            if p:
                p.stdin.close()
                p.wait()
                del sessions[command]
            status = sp.run(args).returncode
        if status or command == 'check':
            print(f'{command} {"failed" if status else "ok"} {time.perf_counter()-start:.3f}s', flush=True)
        else:
            link(start, prepared)
finally:
    for p in sessions.values():
        p.stdin.close()
        p.wait()
sys.exit(status)
