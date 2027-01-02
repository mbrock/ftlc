# Change a running C++ program

This experiment in the Filnix fork of FTLC replaces function bodies between
frames. The running program keeps its stack, heap, globals and thread-local
storage. The compiler and program are separate processes. A compile error
leaves the last working revision running.

## Try the ring

Use x86-64 Linux or Apple Silicon, Python 3.9+, the system C compiler and
an [upstream 0.5.9 binary](https://github.com/rysana-os/ftlc/releases/tag/0.5.9)
on `PATH` as `ftlc`. In Bash at the root of this fork:

```bash
target=x64-linux
flags=(-std=c++23 -Isrc -Ibuild/gen)
if [[ $(uname -sm) == 'Darwin arm64' ]]; then
  target=a64-macos
  flags+=(-DFTL_ARCH_A64 -DFTL_OS_MACOS)
fi
mkdir -p build/gen
ftlc -std=c++23 -O3 src/tools/mkembed.cpp -o build/mkembed
build/mkembed src build/gen "$target"
ftlc "${flags[@]}" -O0 src/tools/mkimage.cpp -o build/mkimage
build/mkimage build/gen/libimage.bin build/gen/libimage_embed.cpp
ftlc "${flags[@]}" -O3 src/unity.cpp -o build/ftlc
export FTLC=$PWD/build/ftlc
python3 -B examples/live/check.py
python3 -B examples/live/ring.py
```

The test deliberately compiles bad edits. After it exits successfully the
watcher builds the host. Leave it running. In another terminal at least 80
columns wide and 34 lines tall, run `./build/ring-live`. In
[ring.cc](ring.cc), change the return statement in `radius` to:

```cpp
return 1.7 + .55 * cos(3*u);
```

Save, then try `cos(5*x)` and `cos(5*u)`. Watch the frame counter and
the shape. Undo back to `return 1.9;` for the original circle. Stop the
ring with Ctrl-C, then type `quit` in the watcher. It removes the private
session directory and its launch link.

## What happens on save

Like [--edit](../moppe/README.md#keep-an-edit-session-open), `--live`
puts one C++ input last and keeps a parser checkpoint after its includes.
Each request forks a worker that checks the other inputs and reparses the
rest of the file with the saved macro environment. The worker can fail
without mutating the checkpoint. Normal edit builds reuse machine code
but still lower the program and link a new executable.

Live builds take a different path:

1. The first worker builds the host. It gives the parent an index of
   expanded body tokens, declarations, call signatures, exception facts
   and text offsets. Each eligible linked function gets a stable entry
   that jumps to its original body unless a table supplies a replacement.
   The compiler keeps those calls out of the inliner.
2. On `update`, the [driver](../../src/driver/live.cpp) compares expanded
   token hashes against the host. [Lowering](../../src/ir/lower.cpp) starts
   at changed bodies and follows calls to previously unreachable helpers.
   It stops at functions already linked in the host. If a caller would
   need a different calling convention or new exception handling, the
   worker refuses the edit.
3. The [linker](../../src/backend/live.cpp) emits only a revision: code,
   constants, imports and a complete table relative to the original host.
   Linux uses `ld -shared -z defs` on a small ELF object. The Apple backend
   writes an ad-hoc signed Mach-O bundle directly. A host address anchor
   resolves imports after loading. Accessors in the host return the
   address of each global, including TLS on the calling thread.
4. The [watcher](../moppe/session.py) publishes the complete file by
   replacing a symlink. The [loader](host.c) checks its session and table
   and resolves the addresses. At the host's chosen boundary one release
   store publishes the table. Entry gates use acquire loads. The loader
   never writes to executable pages.

A revision describes **all differences from the startup program**, not a
diff from the last save. Skipping a save is fine. Undo resets slots to
the original functions, even when no new function needs compiling. Work
per update grows with the number of bodies still different from startup.

## Use a different host

Include [host.hh](host.hh) once, in the translation unit that runs the
loop. Call `ftl::live::poll()` between turns, or split loading from the
decision to switch:

```cpp
auto revision = ftl::live::prepare();
if (revision && ready_for_next_turn()) ftl::live::commit(revision);
```

Use one control thread. `prepare()` returns zero when nothing is pending;
a newer preparation supersedes the old token. `commit()` returns false
for a stale token. The C entry points in `host.c` let a different host
own the same decision. A swap changes subsequent entries. It does not
stop old calls, provide a transaction across worker threads or rewind
state. Join workers first if a turn must use exactly one revision.
Committed images stay mapped for old return addresses and literals.
Restart periodically to reclaim that memory. Only load trusted local builds.

For a custom client, follow [check.py](check.py) for both platform link
commands. Wait for `ready` on stdout, send `build` once, then `update`
per edit and `quit` at the end, each with a newline. The compiler replies
`result N` and writes diagnostics to stderr. Number updates from one,
including failed attempts. Only publish `OUTPUT.update` on status zero
and a successful link. Status 3 means an incompatible edit. Either undo
that edit or restart both processes. A syntax error needs only a new save.

## Scope and cost

This is an opt-in development mode for ordinary, already linked C++
function bodies at `-O0` without debug info. Keep the input list, headers,
declarations, data layout, dispatch identities and exception behavior
fixed. Avoid templates, deduced returns, constructors, lambdas, local
statics and coroutines in editable bodies. New instantiations or a new
global reference can require a fresh host. The checks are conservative,
not a complete proof of C++ compatibility. Use a full build to ship.

In Moppe we changed the wisp lifetime in `game_step.cc` four ways: a
literal, a conditional, a multi-line calculation and an environment
lookup. We repeated the sequence in three fresh sessions per mode on a
six-core virtual Apple M6, `-O0 -j6`, with generated inputs ready. After
startup the median `--edit` build command took **577 ms** to produce an
executable. `--live` took **86 ms** to publish a revision, **99 ms**
including file detection. The initial live build took **2.47 s**. These
are build times, not times to show a frame. The virtual Mac ran the ring
and loader tests but lacked Metal 4. On Linux we also applied edits and
undos to the same running Vulkan game, including a rejected units error.
