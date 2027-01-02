"""Exercise the shader driver without a GPU. Run with FTLC=.../build/ftlc."""
import os
from pathlib import Path
import subprocess as sp
import tempfile

here = Path(__file__).resolve().parent
compiler = os.environ.get('FTLC', 'ftlc')
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / 'shader'
    for source, entry in [('packed', 'packed'), ('uniforms', 'uniform'), ('loop', 'loop'), ('cutout', 'cutout'),
                          ('scene_copy', 'scene_copy'), ('attributes', 'mesh')]:
        sp.run([compiler, f'--vertex={entry}_vertex', f'--fragment={entry}_fragment',
                here / f'{source}.cc', '-o', out], check=True)
        for stage in ['vertex', 'fragment']:
            sp.run(['spirv-val', '--target-env', 'vulkan1.2', f'{out}.{stage}.spv'], check=True)

    for flags, strict in [([], True), (['-ffp-contract=fast'], False),
                          (['-ffp-contract=fast', '-ffp-contract=off'], True)]:
        sp.run([compiler, *flags, '--vertex=uniform_vertex', '--fragment=uniform_fragment',
                here / 'uniforms.cc', '-o', out], check=True)
        for stage in ['vertex', 'fragment']:
            text = sp.check_output(['spirv-dis', f'{out}.{stage}.spv'], text=True)
            if ('NoContraction' in text) != strict:
                raise SystemExit(f'{stage}: wrong contraction policy for {flags}')

    for entry, shape in [('reduce', '64 1 1'), ('copy_tile', '16 4 1')]:
        sp.run([compiler, f'--compute={entry}', here / 'groups.cc', '-o', out], check=True)
        sp.run(['spirv-val', '--target-env', 'vulkan1.2', out], check=True)
        text = sp.check_output(['spirv-dis', out], text=True)
        if 'LocalSize ' + shape not in text:
            raise SystemExit(f'{entry}: expected workgroup dimensions {shape}')
        if entry == 'copy_tile' and 'OpStore' not in text:
            raise SystemExit('copy_tile: dropped the write inside the void helper')

    # Equal block sizes are insufficient: a matrix and a column can trade places.
    result = sp.run([compiler, '--vertex=uniform_vertex', '--fragment=wrong_fragment',
                     here / 'uniforms.cc', '-o', out], stderr=sp.PIPE, text=True)
    if not result.returncode or 'incompatible resource layouts' not in result.stderr:
        raise SystemExit('mismatched uniform layout did not produce the expected diagnostic: ' + result.stderr)

    result = sp.run([compiler, '--vertex=cutout_vertex', '--fragment=smooth_fragment',
                     here / 'cutout.cc', '-o', out], stderr=sp.PIPE, text=True)
    if not result.returncode or 'interpolation' not in result.stderr:
        raise SystemExit('flat and smooth varyings did not produce the expected diagnostic: ' + result.stderr)
