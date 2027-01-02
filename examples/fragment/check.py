"""Exercise the shader driver without a GPU. Run with FTLC=.../build/ftlc."""
import os
from pathlib import Path
import subprocess as sp
import tempfile

here = Path(__file__).resolve().parent
compiler = os.environ.get('FTLC', 'ftlc')
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / 'shader'
    for source, entry in [('packed', 'packed'), ('uniforms', 'uniform'), ('loop', 'loop'),
                          ('scene_copy', 'scene_copy'), ('attributes', 'mesh')]:
        sp.run([compiler, f'--vertex={entry}_vertex', f'--fragment={entry}_fragment',
                here / f'{source}.cc', '-o', out], check=True)
        for stage in ['vertex', 'fragment']:
            sp.run(['spirv-val', '--target-env', 'vulkan1.2', f'{out}.{stage}.spv'], check=True)

    sp.run([compiler, '--compute=reduce', here / 'groups.cc', '-o', out], check=True)
    sp.run(['spirv-val', '--target-env', 'vulkan1.2', out], check=True)

    # Equal block sizes are insufficient: a matrix and a column can trade places.
    result = sp.run([compiler, '--vertex=uniform_vertex', '--fragment=wrong_fragment',
                     here / 'uniforms.cc', '-o', out], stderr=sp.PIPE, text=True)
    if not result.returncode or 'incompatible resource layouts' not in result.stderr:
        raise SystemExit('mismatched uniform layout did not produce the expected diagnostic: ' + result.stderr)
