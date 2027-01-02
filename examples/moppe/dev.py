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
if 'HEADERS' in os.environ:
    headers = Path(os.environ['HEADERS']).resolve()
else:
    # Expose the native SDKs but not the host C or C++ standard libraries.
    # On Nix and multiarch distributions they span several include roots.
    headers = out / 'include'
    headers.mkdir(exist_ok=True)
    search = sp.run(['cc', '-E', '-v', '-x', 'c', '-'], input='', capture_output=True, text=True, check=True)
    roots = [Path(line.strip()) for line in search.stderr.splitlines() if line.startswith(' /')]
    for name in ('SDL3', 'vulkan', 'vk_video', 'linux', 'asm', 'asm-generic'):
        source = next((p / name for p in roots if (p / name).is_dir()), None)
        if not source:
            sys.exit(f'Cannot find {name} in the C compiler search path. Set HEADERS to an SDK overlay.')
        dest = headers / name
        if dest.is_symlink():
            if dest.readlink() == source:
                continue
            dest.unlink()
        dest.symlink_to(source)
focus = None
reload = sys.argv[2:3] == ['--live']
if reload or sys.argv[2:3] == ['--edit']:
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
libs = ['-lSDL3', '-lvulkan', '-lm', '-pthread']


def link(start, prepared):
    compiled = time.perf_counter()
    sp.run(['cc', obj, *libs, '-o', out / (target + '-ftlc')], check=True)
    end = time.perf_counter()
    print(f'prepare {prepared-start:.3f}s, compile {compiled-prepared:.3f}s, '
          f'link {end-compiled:.3f}s, total {end-start:.3f}s', flush=True)


if reload:
    from session import live
    sys.exit(live(focus, compiler, flags, out / (target + '-live'), prepare, libs))
if focus:
    from session import edit
    sys.exit(edit(focus, compiler, flags, obj, prepare, link))

start = time.perf_counter()
sources = prepare()
print(f'Compiling {len(sources)} sources', flush=True)
prepared = time.perf_counter()
result = sp.run([compiler, '--native-object', *flags, *sources, '-o', obj])
if result.returncode:
    sys.exit(result.returncode)
link(start, prepared)
