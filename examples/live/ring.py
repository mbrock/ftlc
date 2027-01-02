"""Watch ring.cc and build a terminal demo using the same driver as Moppe."""
from pathlib import Path
import os
import sys

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent / 'moppe'))
from session import live

source = here / 'ring.cc'
libs = [] if sys.platform == 'darwin' else ['-pthread', '-lm']
build = Path('build').resolve()
build.mkdir(exist_ok=True)
sys.exit(live(source, os.environ.get('FTLC', build / 'ftlc'), ['-std=c++23', '-O0'],
              build / 'ring-live', lambda: [source], libs))
