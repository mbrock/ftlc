#!/usr/bin/env python3
"""Time full rebuilds from the patched Moppe checkout, using build.sh's source list."""
import argparse
import json
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('build', nargs='?', default='build')
parser.add_argument('-j', type=int, default=8)
parser.add_argument('--runs', type=int, default=3)
args = parser.parse_args()
if min(args.j, args.runs) < 1:
    parser.error('jobs and runs must be positive')

env = dict(os.environ, LC_ALL='C', FTLC_NOCACHE='1', TIMEFORMAT='wall=%3R')
for key in ('FTLC_VERIFY_IR', 'FTLC_VERIFY_MEMO'):
    env.pop(key, None)
cmd = ['bash', Path(__file__).with_name('build.sh'), args.build, f'-j{args.j}', '--time=json']
print(f'460 sources, -O3 -j{args.j}, seconds; first build excluded', flush=True)
print('run        compile     link    build      lex    parse    lower  opt+gen    write', flush=True)
samples = []
for i in range(args.runs + 1):
    result = subprocess.run(cmd, env=env, capture_output=True, text=True)
    if result.returncode or 'Compiling 460 sources in one invocation' not in result.stdout:
        sys.exit(result.stdout + result.stderr + '\nExpected a successful 460-source Moppe build')
    compile_s, link_s = map(float, re.findall(r'^wall=([0-9.]+)$', result.stderr, re.M))
    phases = json.loads(next(line for line in result.stderr.splitlines() if line.startswith('{"lex":')))
    # The driver's JSON calls the combined optimizer/backend "optimize" and object writing "codegen".
    row = [compile_s, link_s, compile_s + link_s] + [phases[k] for k in ('lex', 'parse', 'lower', 'optimize', 'codegen')]
    if i:
        samples.append(row)
    print(f'{i or "warmup":<10}', *(f'{v:8.3f}' for v in row), flush=True)
print('median    ', *(f'{median(col):8.3f}' for col in zip(*samples)))
