"""On-save FTLC checks, builds and live revisions for Linux and Mac."""
import os
from pathlib import Path
import select
import subprocess as sp
import sys
import tempfile
import time


def commands(focus, live=False, manifest=None):
    if not sys.stdin.isatty():
        if live:
            yield 'build'
        for line in sys.stdin:
            yield line.strip()
        return
    if live:
        print(f'Reloading {focus} on save. Type update or quit.', flush=True)
    else:
        print(f'Checking {focus} on save. Type build, check or quit.', flush=True)
    last = None
    paths = [focus]
    if manifest:
        started = time.time_ns()
        yield 'build'
        paths = [Path(os.fsdecode(path)) for path in manifest.read_bytes().split(b'\0') if path]
        print(f'Watching {len(paths)} project inputs.', flush=True)

    def stamp(path):
        try:
            s = path.stat()
            return s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns
        except FileNotFoundError:  # An editor may replace the file on save.
            return None

    while True:
        saved = [stamp(path) for path in paths]
        if manifest and last is None:
            # The first scan follows the host build. Catch an edit made in
            # that interval instead of silently accepting it as the baseline.
            last = [] if any(s is None or s[3] >= started for s in saved) else saved
        if saved != last:
            first = last is None
            last = saved
            yield ('build' if first else 'update') if live else 'check'
        if select.select([sys.stdin], [], [], .01)[0]:
            line = sys.stdin.readline()
            if not line:
                return
            yield line.strip()


def focused_sources(prepare, focus):
    sources = prepare()
    if focus not in sources or focus.suffix not in ('.cc', '.cpp', '.cxx'):
        sys.exit('Select a C++ source in this target without a compatibility patch')
    sources.remove(focus)
    sources.append(focus)
    return sources


def send(p, command):
    p.stdin.write(command + '\n')
    p.stdin.flush()
    reply = p.stdout.readline().split()
    if len(reply) != 2 or reply[0] != 'result':
        sys.exit('FTLC edit session stopped')
    return int(reply[1])


def live(focus, compiler, flags, program, prepare, libs=()):
    # The executable, loader, and immutable revisions belong to just this
    # session. A second build can never steer a game that is already running.
    runtime = Path(__file__).resolve().parents[1]
    start = time.perf_counter()
    project = focus.is_dir()
    header = focus.suffix in ('.hh', '.hpp', '.hxx', '.h')
    sources = prepare() if project or header else focused_sources(prepare, focus)
    with tempfile.TemporaryDirectory(dir=program.parent, prefix='.live-') as name:
        folder = Path(name)
        host = folder / 'host'
        helper = runtime / 'live/host.c'
        mode = f'--live-project={focus}' if project else f'--live-header={focus}' if header else '--live'
        args = [compiler, mode, '--c-first', *flags, f'-I{runtime}', f'-DFTLC_LIVE_DIR="{folder}"']
        if libs:
            args.append('--native-object')
            output = folder / 'host.o'
        else:
            library = folder / 'host.dylib'
            sp.run(['cc', '-O2', '-dynamiclib', helper, '-o', library], check=True)
            args.append(f'-DFTLC_LIVE_DYLIB="{library}"')
            output = host
        args.extend([*sources, '-o', output])
        with sp.Popen(args, stdin=sp.PIPE, stdout=sp.PIPE, text=True) as p:
            try:
                if p.stdout.readline() != 'ready\n':
                    return 1
                revision = status = 0
                manifest = Path(str(output) + '.inputs') if project else None
                for command in commands(focus, live=True, manifest=manifest):
                    if command == 'quit':
                        break
                    if command == 'build' and not host.exists():
                        status = send(p, 'build')
                        if status:
                            return status
                        if libs:
                            sp.run(['cc', '-O2', output, helper, *libs, '-ldl', '-o', host], check=True)
                        if program.exists() and not program.is_symlink():
                            sys.exit(f'Refusing to replace {program}')
                        link = folder / 'run'
                        link.symlink_to(host)
                        link.replace(program)
                        print(f'Live host ready in {time.perf_counter()-start:.3f}s. Run {program}', flush=True)
                        continue
                    if command != 'update':
                        print('Expected update or quit.', file=sys.stderr)
                        continue
                    start = time.perf_counter()
                    revision += 1
                    status = send(p, 'update')
                    compiled = time.perf_counter()
                    if not status:
                        update = Path(str(output) + '.update')
                        image = folder / str(revision)
                        if libs:
                            status = sp.run(['ld', '-shared', '-z', 'defs', '-o', image, update]).returncode
                        else:
                            update.rename(image)
                    if status:
                        print(f'update failed {time.perf_counter()-start:.3f}s; keeping previous code', flush=True)
                        if status == 3:
                            print('Undo the incompatible edit or restart the watcher and host.', flush=True)
                        continue
                    link = folder / 'next'
                    link.symlink_to(image.name)
                    link.replace(folder / 'current')
                    end = time.perf_counter()
                    print(f'Published revision {revision}: compile {compiled-start:.3f}s, '
                          f'link {end-compiled:.3f}s, total {end-start:.3f}s', flush=True)
                return status
            finally:
                p.stdin.close()
                if program.is_symlink() and program.readlink() == host:
                    program.unlink()


def edit(focus, compiler, flags, output, prepare, link=None):
    # Each mode has its own checkpoint. A check only parses the focused
    # file and its headers. A build refreshes generated inputs first.
    sessions = {}

    def close(command):
        p = sessions.pop(command)
        p.stdin.close()
        p.wait()

    def request(command, args):
        warm = [compiler, '--edit', *args]
        if command in sessions and sessions[command].args != warm:
            close(command)
        if command not in sessions:
            p = sessions[command] = sp.Popen(warm, stdin=sp.PIPE, stdout=sp.PIPE, text=True)
            if p.stdout.readline() != 'ready\n':
                close(command)
                return p.returncode or 1
        return send(sessions[command], command)

    status = 0
    sources = None
    try:
        for command in commands(focus):
            if command == 'quit':
                break
            if command not in ('check', 'build'):
                print('Expected check, build or quit.', file=sys.stderr)
                status = 2
                continue
            start = time.perf_counter()
            if command == 'build' or sources is None:
                sources = focused_sources(prepare, focus)
            if command == 'build':
                args = ['--c-first', *flags, *sources, '-o', output]
                if link:
                    args.insert(0, '--native-object')
            else:
                args = ['-fsyntax-only', *flags, focus]
            prepared = time.perf_counter()
            reused = command in sessions and sessions[command].args[2:] == args
            status = request(command, args)
            if status == 3 and reused:
                # A header edit invalidates the old prefix. Keep the new
                # one for the next save instead of paying for it twice.
                close(command)
                status = request(command, args)
            if status == 3:
                # This file needs a feature the checkpoint cannot handle.
                if command in sessions:
                    close(command)
                status = sp.run([compiler, *args]).returncode
            if status or command == 'check' or not link:
                print(f'{command} {"failed" if status else "ok"} {time.perf_counter()-start:.3f}s', flush=True)
            else:
                link(start, prepared)
    finally:
        for command in list(sessions):
            close(command)
    return status
