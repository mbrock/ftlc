"""On-save FTLC checks and full builds for Moppe's Linux and Mac drivers."""
import select
import subprocess as sp
import sys
import time


def commands(focus):
    if not sys.stdin.isatty():
        for line in sys.stdin:
            yield line.strip()
        return
    print(f'Checking {focus} on save. Type build, check or quit.', flush=True)
    last = None
    while True:
        try:
            stat = focus.stat()
            saved = (stat.st_ino, stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns)
        except FileNotFoundError:  # An editor may replace the file on save.
            saved = last
        if saved != last:
            last = saved
            yield 'check'
        if select.select([sys.stdin], [], [], .01)[0]:
            line = sys.stdin.readline()
            if not line:
                return
            yield line.strip()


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
        p = sessions[command]
        p.stdin.write(command + '\n')
        p.stdin.flush()
        reply = p.stdout.readline().split()
        if len(reply) != 2 or reply[0] != 'result':
            sys.exit('FTLC edit session stopped')
        return int(reply[1])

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
                sources = prepare()
                if focus not in sources or focus.suffix not in ('.cc', '.cpp', '.cxx'):
                    sys.exit('--edit needs a C++ source in this target without a compatibility patch')
                sources.remove(focus)
                sources.append(focus)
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
