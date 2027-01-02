#!/usr/bin/env python3
"""Build the Linux game without patching the checkout. Run from Moppe's root."""
import os
from pathlib import Path
import re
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

sp.run(['ninja', '-C', build, 'moppe-snapshot-build', 'moppe_nhal_world_spirv',
        'moppe_nhal_orogeny_spirv', 'moppe_site_shaders'], check=True)
commands = sp.check_output(['ninja', '-C', build, '-t', 'commands', target], text=True)
sources = []
for line in commands.splitlines():
    # Like the CMake build without jwt-cpp, use Freja's offline implementation.
    if ' -c ' not in line or re.search(r'CMakeFiles/moppe-(nxt-net|login)\.dir/', line):
        continue
    source = Path(shlex.split(line)[-1])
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
    sources.append('moppe/tools/world_fingerprint.cc')
elif target == 'moppe-tests':
    # This test relies on another file in its CMake unity batch for meters_t.
    tree = Path('tests/render/tree_archetypes_test.cc')
    (out / tree).parent.mkdir(parents=True, exist_ok=True)
    (out / tree).write_text('#include <moppe/gfx/math.hh>\n' + tree.read_text())
    sources[sources.index(tree)] = out / tree
includes = ['.', headers, 'nxt/src', 'third_party/box3d/src', 'third_party/box3d/include',
            'third_party/nanoarrow', 'third_party/zstd', build / 'capture', build / 'nhal-orogeny',
            build / 'nhal-world', build / 'site-shaders']
if 'UNITS' in os.environ:
    includes.extend(Path(os.environ['UNITS']) / 'src' / part / 'include'
                    for part in ('core', 'systems', 'utility'))
else:
    includes.append(example / 'include')
flags = ['-std=c++23', '-O3', '-ffp-contract=off', '-DNDEBUG', '-DBOX3D_DOUBLE_PRECISION',
         '-DNANOARROW_IPC_WITH_ZSTD', '-DCORE_MATH_IGNORE_FLAGS', '-DNXT_RT_ENABLE_TRACE=0',
         f'-DMOPPE_SOURCE_DIR="{root}"', *(f'-I{i}' for i in includes)]
if target != 'moppe-world':
    flags.append('-DMOPPE_GPU_EVOLUTION')
if target == 'moppe-tests':
    flags.append(f'-DMOPPE_TEST_SOURCE_DIR="{root}"')
print(f'Compiling {len(sources)} sources', flush=True)
obj = out / (target + '.o')
start = time.perf_counter()
result = sp.run([compiler, '--native-object', *flags, *sys.argv[2:], *sources, '-o', obj])
if result.returncode:
    sys.exit(result.returncode)
compiled = time.perf_counter()
sp.run(['cc', obj, '-lSDL3', '-lvulkan', '-lm', '-pthread', '-o', out / (target + '-ftlc')], check=True)
end = time.perf_counter()
print(f'compile {compiled-start:.3f}s, link {end-compiled:.3f}s, total {end-start:.3f}s')
