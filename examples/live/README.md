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

## Watch a project

Use `--live-project=DIR` to edit more than one C++ file at a time. The
compiler watches the actual sources and included headers under `DIR`,
not every file on disk. It writes their absolute, NUL-separated paths
to `OUTPUT.inputs` for the watcher. C sources and headers shared with C
stay fixed. Start a new session to change the input list or build flags.

In Moppe, run `make ftlc FTLC_LIVE=.` and launch the printed executable.
Try changing a camera distance, a vehicle threshold, then the egg limit
below. Save without reverting the earlier changes. The next module keeps
all three edits. Undo just the camera edit and it keeps the other two.

The compiler keeps a checkpoint before the first input read, so even the
first source can change. After type checking, it keeps the program and
a map from selected physical source spans to expressions. For a
decimal `float` in an eligible source body, FTLC checks the token and
its neighbours and updates the typed expression in a private worker.
For a local `constexpr` object, it reruns the original constructor to
get the new bytes. Macros, other compile-time uses and ambiguous spans
can send the edit back to the first checkpoint.

After a full recheck the compiler can keep **one more** typed program.
It tries the startup copy first, so undo can restore the original code
even after a failed edit. The newer copy has its own observations and
retains the set of functions that differed from startup. Every revision
includes those functions too, even if a previous update never loaded.

In one Linux Vulkan game, 13 numeric changes to the camera, vehicle,
travel controls and game tick took **105 ms** at the median from request
to publication (83 to 118 ms). To try the harder case, insert a log line
in `MoppeGame::tick` that prints a `float`, then change that number five
times. In a paired Linux build test, adding the line still took seconds.
The five subsequent saves took a median of **93 ms** with the newer copy
and **7.66 s** without it. Each typed process held about 2 GiB resident.
We checked the six printed values and undo in one running game. Timings
exclude watching and drawing. For repeated structural changes in one
source file, use `--live` and its much later parser checkpoint.

## Edit a shared header

Use `--live-header=path/to/tuning.hh` instead of `--live`. Pass the same
C++ source files as before. The header must be included by the program.
This restricts edits to one header, but its consumers can live in different
translation units. The [Moppe client](../moppe/session.py) selects this
mode for `.hh`, `.hpp`, `.hxx` and `.h` files and project mode for a directory.

Try the two-file example after building the compiler above:

```bash
python3 -B examples/live/dependencies.py 1000 21
python3 -B examples/live/dependencies.py --project 1000 21
```

The example calls `colour(7)` at compile time in 1,000 functions. Change
`return x+4;` to `return x+2+2;` and FTLC evaluates the shared query
once. Its answer is still 11, so no caller needs new code. Change it to
`return x+5;` and the answer becomes 12. The test calls every function in
the same running process after each edit. It also changes a constant that
one function reads directly and another reads through two `constexpr`
calls. Changing 6 to 11 changes the direct reader, while the second
reader's `(1 + capacity) % 5` stays at 2.

The graph records **what the caller used**. The evaluator identifies a
scalar call by its definition, evaluation mode and up to four converted
arguments. A failed constant-expression probe counts too. The driver
maps each result to the functions that consumed it. It also tracks reads
of folded namespace constants, the bytes of local literal images, and
observations of source lines and columns. Runtime calls still use entry
gates, so changing a callee alone does not require rebuilding its callers.

There are three outcomes on a save:

1. For a simple integer edit, a worker forks from the typed program. It
   parses the changed expression, follows calls to affected queries and
   repeats any recorded arithmetic in dependency order. If all the final
   constants in a caller are unchanged, its original code still works.
2. If the worker cannot account for every use, it asks the earlier
   checkpoint to preprocess and parse the program again. This preserves
   the macro environment of each translation unit. The driver compares
   the observations against startup and still lowers only affected code.
3. If a value escapes into a type, host storage or another context that
   cannot be replaced safely, the compiler requests a restart. A syntax
   error also leaves the previous revision running. Undo or fix the edit
   to continue without restarting.

The integer fast path deliberately accepts a narrow syntax: a direct decimal
`constexpr int` initializer or a single-line return expression in an
eligible scalar function. Replacement expressions can use integer
literals, parameters, parentheses and `+ - * / %`. A macro, a new name
or even a comment outside a retained span can send an edit through the
full frontend. The extra checkpoint keeps the typed program resident.

The benchmark reports two medians. **Compiler** covers the `update`
request, including bundle generation on Apple Silicon. **Write to verified
host reply** includes the write, compiler, Linux system link if needed,
publication, loading and validation of every answer. It excludes file
watching and rendering. The `reparse` control makes the same change as
`changed` and adds a trailing comment to force a full frontend pass.

To try a real header, use [Moppe's live branch](https://github.com/mbrock/moppe/tree/experiment/ftlc-loop)
with `FTLC_ROOT` set to this fork's checkout containing `build/ftlc`:

```bash
make ftlc FTLC_LIVE=moppe/game/basket.hh
```

Run the executable the watcher prints. Change `basket_holds_eggs` from
6 to 9. The interaction prompt and `take_egg` in two different `.cc`
files need new code. In five paired edits on x86-64 Linux the median
time through linking was **95 ms** for the retained program and **8.10 s**
with an extra comment forcing a reparse. Both paths lowered the same two
functions. Undo lowered none. This measures a warm compiler and linker,
not the time to render the next frame.

## Change what a call means

The same [two-file test](dependencies.py) starts with `using base::gain;`
in the header. Both `gain(8)` and `gain(1.5)` select the `double` overload.
Add `using exact::gain;` to bring an existing `int` overload into scope.
Neither caller changed text. Only the integer call changes target, so
FTLC replaces one caller. Importing a `long` overload instead makes the
integer call ambiguous. The diagnostic leaves the last good code running.

These edits take the full frontend path. FTLC repeats lookup, then
compares the checked bodies, including the selected definitions, implicit
conversions and folded results. A namespace-scope `using A::name;` that
imports functions can change. Type aliases and `using namespace` stay
fixed. For a single `int` literal used as a default argument, the parser
records the calls that omitted that argument. Explicit arguments have no
such dependency.

One template body can supply several existing runtime specializations.
Each has its own entry. Even a literal edit goes back to the parser:
`T(2.5f)` may still be a float in one specialization while another has
already converted it to the integer `2`. Changing it to `T(4.5f)` needs
both. A different set of specializations can require a restart.

The compiler also compares completed class layouts, including fields,
bit positions, bases and virtual slots. Swapping two `int` fields keeps
the size and alignment but still invalidates the host.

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

This is an opt-in development mode for C++ at `-O0` without debug info.
Keep the input list, other files, signatures, data layout, dispatch
identities and exception behavior fixed. Methods defined inside their
class can change too. A function containing lambdas can change around
them. Their code may depend on a constant from the enclosing function,
so FTLC replaces it too, keeping the lambda body and capture layout fixed.
Avoid deduced returns, constructors, local statics and coroutines.
New instantiations or a new global reference can require a fresh host.
The checks are conservative, not a complete proof of C++ compatibility.
Use a full build to ship.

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
