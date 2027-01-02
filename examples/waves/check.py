"""Run one FTLC edit session and one Vulkan process. Linux x86-64."""
from pathlib import Path
import os, select, statistics, struct, subprocess as sp, tempfile, time

here = Path(__file__).resolve().parent
live = here.parent / 'live'
ftlc = Path(os.environ['FTLC']).resolve()
cxx = os.environ.get('CXX', 'g++')
original = (here / 'waves.cc').read_text()
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    def run(*cmd):
        sp.run(cmd, cwd=out, check=True)

    run('cc', '-DFTLC_LIVE_GPU', '-O2', '-c', live / 'host.c')
    run(cxx, '-std=c++20', '-O2', '-c', here / 'vulkan.cc')
    (out / 'shader.S').write_text('''.section .rodata
.balign 4
.global shader_start, shader_end
shader_start: .incbin "wave.spv"
shader_end:
.section .note.GNU-stack,"",@progbits
''')
    source = out / 'waves.cc'
    args = [ftlc, '--live', '-O0', '-std=c++23', f'-I{live}', f'-I{here}',
            f'-DFTLC_LIVE_DIR="{out}"', '--native-object', here / 'main.cc', source, '-o', 'game.o']
    source.write_text(original)
    with sp.Popen(args, cwd=out, env=dict(os.environ, FTLC_GPU_ENTRY='advance'),
                  stdin=sp.PIPE, stdout=sp.PIPE, text=True) as compiler:
        assert compiler.stdout.readline() == 'ready\n'
        def build(rev, text, expected=0, omit=False):
            source.write_text(text)
            obj = 'game.o.update' if rev else 'game.o'
            binary = out / (obj + '.spv')
            binary.unlink(missing_ok=True)
            t = time.perf_counter()
            compiler.stdin.write('update\n' if rev else 'build\n')
            compiler.stdin.flush()
            response = compiler.stdout.readline().strip()
            print(f'{rev}: FTLC {(time.perf_counter()-t)*1000:.3f} ms, {response}', flush=True)
            assert response == f'result {expected}', response
            if expected:
                return
            binary.replace(out / 'wave.spv')
            run('spirv-val', '--target-env', 'vulkan1.2', 'wave.spv')
            if 'WAVE_OUTPUT' in os.environ:
                (Path(os.environ['WAVE_OUTPUT']) / f'wave{rev}.spv').write_bytes((out / 'wave.spv').read_bytes())
            run('as', 'shader.S', '-o', 'shader.o')
            if rev:
                run('ld', '-shared', '-z', 'defs', obj, *([] if omit else ['shader.o']), '-o', str(rev))
                (out / 'next').symlink_to(str(rev))
                (out / 'next').replace(out / 'current')
            else:
                run(cxx, obj, 'host.o', 'vulkan.o', 'shader.o', '-lvulkan', '-ldl', '-pthread', '-o', 'game')

        build(0, original)
        with sp.Popen([out / 'game'], stdin=sp.PIPE, stdout=sp.PIPE, text=True) as game:
            height = 0
            def turn(rev, scale):
                global height
                game.stdin.write('.')
                game.stdin.flush()
                if not select.select([game.stdout], [], [], 15)[0]:
                    game.kill()
                    raise SystemExit('host timeout')
                line = game.stdout.readline().strip()
                print(f'active, scale, height: {line}', flush=True)
                height = struct.unpack('f', struct.pack('f', (height + scale) * 0.5))[0]
                assert line == f'{rev} {scale:.9g} {height:.9g}', (rev, scale, height, line)

            turn(0, 0.5)
            wide = original.replace('4.0f', '8.0f')
            build(1, wide)
            turn(1, 0.15625)
            build(2, original.replace('float x', 'double x'), expected=1)
            turn(1, 0.15625)
            build(3, original.replace('4.0f', '1.0f'), omit=True)
            turn(1, 0.15625)
            build(4, original.replace('4.0f', '2.0f'))
            turn(4, 1)
            build(5, original)
            turn(5, 0.5)
            # Change the expression tree, then sweep 20 distinct linear ramps.
            times = []
            for i in range(1, 21):
                gain = i / 32
                linear = original.replace('t * t * (3.0f - 2.0f * t)', f't * {gain}f')
                start = time.perf_counter()
                build(5 + i, linear)
                turn(5 + i, gain / 2)
                times.append((time.perf_counter() - start) * 1000)
            print('save through checked dispatch (ms):', times)
            print('median ms:', statistics.median(times))
            game.stdin.write('q')
            game.stdin.flush()
            assert game.wait(timeout=5) == 0
        compiler.stdin.close()
        assert compiler.wait(timeout=5) == 0
