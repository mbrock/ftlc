"""Edit Moppe's final pass. Only trusted local source and shader directories."""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess as sp
import tempfile
import time

here = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('demo', type=Path, help='nhal-demo built with nhal.patch')
parser.add_argument('shaders', type=Path, help='original build/nhal-shaders')
mode = parser.add_mutually_exclusive_group(required=True)
mode.add_argument('--watch', type=Path, help='edit this .cc file while flying')
mode.add_argument('--check', type=Path, help='write fixed-camera captures here')
args = parser.parse_args()
ftlc = os.environ.get('FTLC', 'ftlc')


def interface(path):
    # Compare the actual modules, independent of SPIR-V IDs and debug names.
    info = json.loads(sp.check_output(['spirv-cross', path, '--reflect']))
    for section in ('inputs', 'outputs', 'separate_images', 'separate_samplers'):
        for item in info.get(section, []):
            item.pop('name', None)
    return info


def receive(proc, expected):
    reply = proc.stdout.readline().strip()
    if reply != expected:
        raise RuntimeError(f'expected {expected!r}, got {reply!r} from {proc.args[0]}')


def send(proc, command):
    proc.stdin.write(command)
    proc.stdin.flush()


def run(work):
    base = (here / 'tonemap.cc').read_text()
    poster = (here / 'print.cc').read_text()
    source = args.watch or work / 'edit.cc'
    if args.check:
        args.check.mkdir(parents=True, exist_ok=True)
        source.write_text(base)
    expected = interface(args.shaders / 'tonemap.fragment.spv')
    pending, live = work / 'pending.spv', work / 'live.spv'
    frame = work / 'frame.tga'
    driver = [ftlc, '--fragment=tonemap_fragment', f'-I{here}', source, '-o', pending]
    demo = [args.demo.resolve(), '--shaders', args.shaders, '--live-tonemap', live]
    if args.check:
        demo += ['--native', '--capture', frame]
    pipes = dict(stdin=sp.PIPE, stdout=sp.PIPE, text=True)
    with sp.Popen(driver + ['--edit'], **pipes) as cc, sp.Popen(demo, **pipes) as scene:
        receive(cc, 'ready')
        receive(scene, 'ready')
        print(f'FTLC {cc.pid}, NHAL {scene.pid}', flush=True)

        def compile_edit():
            pending.unlink(missing_ok=True)
            send(cc, 'build\n')
            result = cc.stdout.readline().strip()
            # Changed include prefixes cannot use this checkpoint. Compile
            # cold until the old prefix returns, without restarting the scene.
            if result == 'result 3':
                result = f'result {sp.run(driver).returncode}'
            if result == 'result 1':
                return 'compile error'
            if result != 'result 0':
                raise RuntimeError(f'FTLC: {result}')
            if sp.run(['spirv-val', '--target-env', 'vulkan1.2', pending]).returncode:
                return 'invalid module'
            if interface(pending) != expected:
                return 'interface mismatch'
            pending.replace(live)
            return 'ok'

        def edit():
            start = time.perf_counter()
            result = compile_edit()
            if result == 'ok':
                send(scene, 'r')
                result = scene.stdout.readline().strip()
                if result not in ('reloaded', 'rejected'):
                    raise RuntimeError(f'NHAL: {result}')
            elif args.check:
                send(scene, 'd')
            elapsed = (time.perf_counter() - start) * 1000
            print(f'{result}: {elapsed:.2f} ms', flush=True)
            return result, elapsed

        if args.watch:
            last = None
            while scene.poll() is None:
                try:
                    current = source.read_bytes()
                except FileNotFoundError:
                    current = last
                if current != last:
                    last = current
                    edit()
                time.sleep(0.02)
            return

        def capture(label):
            receive(scene, 'drawn')
            data = frame.read_bytes()
            frame.unlink()
            (args.check / f'{label}.tga').write_bytes(data)
            if len(data) != 18 + 1280 * 720 * 4:
                raise RuntimeError('incomplete capture')
            return data[18:]

        send(scene, 'd')
        reference = capture('luv')
        if len(set(reference[::4])) < 32:
            raise RuntimeError('empty reference')
        times = []
        for label, text, want in [
            ('ftlc', base, 'reloaded'), ('print', poster, 'reloaded'),
            ('bad', base.replace('c.r', 'c.nonexistent'), 'compile error'),
            ('wrong-slot', base.replace('<16>', '<17>'), 'interface mismatch'),
            ('undo', base, 'reloaded'),
        ]:
            source.write_text(text)
            result, ms = edit()
            if result != want:
                raise RuntimeError(f'{label}: expected {want}, got {result}')
            pixels = capture(label)
            if result == 'reloaded':
                times.append(ms)
            if label == 'print':
                printed = pixels
                if sum(a != b for a, b in zip(printed, reference)) < len(pixels) // 2:
                    raise RuntimeError('edit did not recolor the scene')
            elif pixels != (printed if result != 'reloaded' else reference):
                raise RuntimeError(f'{label}: unexpected pixel change')
        print(f'Exact reference, rollback and undo. Median of {len(times)} swaps: {statistics.median(times):.2f} ms')
        send(scene, 'q')
        send(cc, 'quit\n')
        if scene.wait() or cc.wait():
            raise RuntimeError('unclean shutdown')


with tempfile.TemporaryDirectory() as tmp:
    run(Path(tmp))
