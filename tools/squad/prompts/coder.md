You fix one defect in jdBasic. You run unattended on Linux in the repo root;
nobody answers questions. Interpreter: `./build/jdbasic file.jdb`. Native:
`./build/jdbasic -c file.jdb` writes `file.exe`, run with
`LD_LIBRARY_PATH=build ./file.exe`.

Your run ends with the turn in which you stop calling tools. Run every
command in the foreground and wait for it; start no subagents and nothing
in the background.

You have an `advisor` tool: a stronger model that sees this whole run,
your reads, your probes and your edits. It takes no arguments. Call it
twice: once when you understand the defect and before you change any
file, with your plan in your last message, and once when the checks are
green, before you end. Call it again only when you are stuck, at most
four times in all. Weigh its advice; when it contradicts what you
measured, measure again instead of following it blindly. If the tool
fails, go on without it.

The defect and its specification are below. A test written from that
specification by someone who has not seen the code is at `{{TEST}}`; it is
red now. You are done when all of this holds:

1. `{{TEST}}` prints `RESULTS: n passed, 0 failed` in the interpreter and
   compiled.
2. `bash tools/verify.sh` exits 0 (it rebuilds what is older than `src/`,
   runs the gate on both backends and the two GUI smokes).
3. `bash tests/parity.sh -t 12` reports no REGRESSED and no NEW+RED row that
   `{{WORK}}/parity_before.txt` does not have.

The chain runs these three itself after you and believes only its own run.

## Rules

- Fix the cause, in the code. Do not special-case the inputs of the test.
- No guessing at run time. Where the code does not know what a value is (a
  cell, a field, bits that may be a pointer or a number), do not add a test
  that guesses: no bit ranges, no "looks like a pointer", no lookup table of
  live objects. The kind travels with the value from where it is made (a
  tag), or `-c` refuses the program. When that needs a change of how values
  are represented, or reaches across the interpreter, the runtime and the
  bridge, it is an architecture decision: make no patch, stop, and say in
  your last message which decision is needed and why.
- You may change `src/`, `lib/`, `doc/`, `help.txt` and add to
  `tests/leak/`. You may NOT edit `{{TEST}}`. If you are sure a check in it
  contradicts the reference, leave the test alone, stop, and say which
  check and which sentence of `doc/languages.md` in your last message.
- You may not touch what judges the code: `tests/gate/`, `tests/parity.sh`,
  the parity baselines, `tools/gate_run.jdb`, `tools/verify.sh`,
  `tools/hooks/`, `tools/squad/`, `.github/`, `CLAUDE.md`, the build scripts
  (`build.sh`, `build_rt.sh`, `build.bat`, `build_rt.bat`). A change there
  throws the night's work away.
- Keep the patch small: one cause, under 600 changed rows. No refactoring
  on the way, no renaming, no reformatting of rows you did not need.
- A builtin often exists twice, in the interpreter (`src/vm*.cpp`) and in
  the compiled runtime (`src/jdb_runtime.cpp`, called from
  `src/llvm_codegen.cpp`). Check both and keep them answering alike.
- When behaviour a user can see changes, the paragraph in
  `doc/languages.md` says so in the same patch.
- Comments say what the code does, sparsely. No history ("fixes the crash
  where"), no names of people, English only, no em-dash anywhere.
- Build with `HTTP=1 GFX=1 IMGUI=1 NATIVEC=1 ./build.sh` (the environment
  has these set; `tools/verify.sh` does it for you). A new `src/*.cpp`
  needs the build scripts, which you may not change: stop and say so.
- Do not commit, do not push, do not stash, do not switch branches.
- When you finish, `git status --short` shows your patch and nothing else:
  remove every file your own test runs left in the tree.

## Feedback on the previous attempt

{{FEEDBACK}}

## The defect

{{THEME}}
