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


def interface(pair):
    # Varyings belong to the pair. Only the outer interface must match Luv.
    vert, frag = [json.loads(sp.check_output(['spirv-cross', path, '--reflect'])) for path in pair]
    for info in (vert, frag):
        info.pop('types', None)  # internal vertex return record
        for section in ('inputs', 'outputs', 'separate_images', 'separate_samplers'):
            for item in info.get(section, []):
                item.pop('name', None)
    if vert.pop('outputs', []) != frag.pop('inputs', []):
        raise ValueError('stage interfaces do not match')
    return vert, frag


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
    stages = ('vertex', 'fragment')
    expected = interface([args.shaders / f'tonemap.{s}.spv' for s in stages])
    prefix = work / 'candidate'
    pair = [work / f'candidate.{s}.spv' for s in stages]
    frame = work / 'frame.tga'
    driver = [ftlc, '--vertex=tonemap_vertex', '--fragment=tonemap_fragment', f'-I{here}', source, '-o', prefix]
    demo = [args.demo.resolve(), '--shaders', args.shaders, '--live-tonemap', prefix]
    if args.check:
        demo += ['--native', '--capture', frame]
    pipes = dict(stdin=sp.PIPE, stdout=sp.PIPE, text=True)
    with sp.Popen(driver + ['--edit'], **pipes) as cc, sp.Popen(demo, **pipes) as scene:
        receive(cc, 'ready')
        receive(scene, 'ready')
        print(f'FTLC {cc.pid}, NHAL {scene.pid}', flush=True)

        def compile_edit():
            for path in pair:
                path.unlink(missing_ok=True)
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
            for path in pair:
                if sp.run(['spirv-val', '--target-env', 'vulkan1.2', path]).returncode:
                    return 'invalid module'
            try:
                if interface(pair) != expected:
                    return 'interface mismatch'
            except (ValueError, sp.CalledProcessError):
                return 'invalid interface'
            return 'ok'

        def edit():
            start = time.perf_counter()
            result = compile_edit()
            if result == 'ok':
                # The renderer reads only on command. Don't reuse the paths
                # until it acknowledges the complete pipeline replacement.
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
        mirror = base.replace('p * 0.5f + 0.5f', 'p * float2{-0.5f, 0.5f} + 0.5f')
        for label, text, want in [
            ('ftlc', base, 'reloaded'), ('mirror', mirror, 'reloaded'),
            ('print', poster, 'reloaded'),
            ('bad', base.replace('rgb(c)', 'rgb(c.nonexistent)'), 'compile error'),
            ('bad-lane', base.replace('rgb(c)', 'swizzle(c, 0, 1, 4)'), 'compile error'),
            ('bad-vertex', base.replace('p * 0.5f', 'gpu_fwidth(p) * 0.5f'), 'compile error'),
            ('unlinked', base.replace('float2 uv, Texture', 'float2 uv, float extra, Texture'), 'compile error'),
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
            if label == 'mirror':
                # Each row in the capture holds 1280 BGRA pixels.
                row = 1280 * 4
                reflected = bytearray(len(pixels))
                for y in range(0, len(pixels), row):
                    for c in range(4):
                        reflected[y+c:y+row:4] = reference[y+c:y+row:4][::-1]
                if pixels == reference or max(abs(a-b) for a, b in zip(pixels, reflected)) > 1:
                    raise RuntimeError('vertex-only edit did not mirror the scene')
            elif label == 'print':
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
