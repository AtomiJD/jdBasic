# jdBasic

**A BASIC you can change while it runs, by hand or through an AI agent.**

[![CI](https://github.com/AtomiJD/jdBasic/actions/workflows/ci.yml/badge.svg)](https://github.com/AtomiJD/jdBasic/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE.txt)
[![Latest release](https://img.shields.io/github/v/release/AtomiJD/jdBasic?label=release)](https://github.com/AtomiJD/jdBasic/releases/latest)
[![Try it online](https://img.shields.io/badge/try_it-in_your_browser-brightgreen)](https://jdbasic.org/live/index.html)
[![YouTube](https://img.shields.io/badge/YouTube-Train_jdBasic-red)](https://www.youtube.com/playlist?list=PLowaSH4O3MGq-veO7qSIp-9EntEjY_iPZ)

[![Claude Code pauses the running shooter over MCP, edits one SUB and resumes it](doc/img/live_patching.jpg)](https://youtu.be/s-BRaSy1EQo)

<p align="center"><em>Claude Code pauses a running game over MCP, rewrites one SUB and lets the game continue with its score and enemies unchanged. <a href="https://youtu.be/s-BRaSy1EQo">Video, 73 seconds</a>.</em></p>

jdBasic is a BASIC interpreter with a bytecode VM and APL-style arrays.
2D and 3D graphics, physics, GUI, sound, web and local AI are built in.
Programs can be compiled to a native `.exe`, and an MCP server lets an AI
agent inspect and change a program without restarting it.

**[Try it in the browser](https://jdbasic.org/live/index.html)** · **[Download](https://github.com/AtomiJD/jdBasic/releases/latest)** · **[Take the tour](doc/tour.md)**

## Four examples

### 1. An AI agent edits the program while it runs

Press F6 in the running game and the VM pauses. Ask Claude to turn the ship red
and set the lives to 100, and it changes two variables through `jdb_eval`. Ask
it to move the shield bar 20 pixels up, and it edits the source; `jdb_recompile`
then swaps the changed SUB into the paused program and restores the program
pointer. After resuming, the game continues where it stopped with the new
drawing code. Any MCP client works, for example Claude Code, Cursor, Cline or Zed.

[MCP setup and tool reference](doc/MCP.md) · [Blog post about it](https://www.atomijd.onl/blog-post-19.html)

### 2. Arrays instead of loops

```basic
N = 1000000
X = RND(IOTA(N)) * 2 - 1
Y = RND(IOTA(N)) * 2 - 1
PRINT 4 * SUM(X*X + Y*Y <= 1) / N     ' about 3.14
```

<p align="center"><img src="doc/img/pi_montecarlo.png" width="55%" alt="Monte Carlo estimate of Pi: 28 million darts drawn live in an ImGui window"/></p>

Operators and functions work on whole arrays, as in APL: `IOTA`, `SCAN`,
`OUTER`, `GRADE`, matrices, `SVD`, `FFT`. See [From loops to array pipelines](doc/APL_pipeline.md).

### 3. Windows applications compiled to a native `.exe`

```basic
DIM frm AS DOUBLE = FORM.CREATE("Hello", 320, 200, "MAIN")
DIM btn AS DOUBLE = FORM.BUTTON(frm, "btnGo", "&Go", 110, 80, 100, 28)

SUB BTNGO_CLICK(e AS ARRAY)
    MSGBOX("Hello from jdBasic.", 64, "Hello")
ENDSUB

FORM.RUN(frm)
```

`jdbasic -c hello.jdb` compiles this to `hello.exe`. The VB6 pack carries both
`FORMS` and the native compiler; the link step needs Visual Studio 2022 with
the C++ workload. The compiler is strict: every variable has a `DIM` and every
variable and parameter a type, so a type error stops the build instead of the
running program. Events are bound by name. The controls are Win32 controls,
including menus, toolbars, list views, tabs and MDI windows, and the VS Code
extension has a visual form designer.

<p align="center">
  <img src="doc/img/forms_mdi.png" width="49%" alt="An MDI application with real Win32 windows, menus and a grid, about 40 lines of jdBasic"/>
  <img src="doc/img/vscode_forms_designer.png" width="46%" alt="The VS Code visual form designer editing a .jdform layout"/>
</p>

### 4. Films rendered live, written by Claude

<p align="center">
  <a href="https://youtu.be/xAWiIw8FrX4"><img src="doc/img/film_door24.jpg" width="49%" alt="Door 24: a snowed-in city of circuit boards under a sign Happy Holidays with jdBasic, rendered live by SCENE"/></a>
  <a href="https://youtu.be/LpprGtJNG1U"><img src="doc/img/film_haeckel.jpg" width="49%" alt="Art Forms in Nature: radiolarians, jellyfish and diatoms after Ernst Haeckel as glowing line drawings"/></a>
</p>

`SCENE` is a 3D engine inside jdBasic: shadows, skeletal animation, light from
an environment picture, glTF models, lines and instancing. `PHYSICS` adds rigid
bodies and joints through Jolt. Both films above are single jdBasic programs
that Claude wrote, in a language it was never trained on, from the reference,
the linter and the MCP tools. *Door 24* draws about 1.2 million triangles live
at 60 frames per second in 1080p, to music played by the jdBasic sequencer. *Art Forms
in Nature* turns five plates of Ernst Haeckel into 164 creatures of 3.8 million
line points. Click a picture for the video.

To run one on Windows, unzip "Source code (zip)" of the release, unzip the
**vibe-game-pack** into a folder `build` inside it and start
`jdb\films\haeckel\run.bat`. More films are in [jdb/films](jdb/films/), and
3D demos such as a chain of 394 dominoes in [jdb/demos/gl](jdb/demos/gl/).

## Getting started

- **In the browser:** [jdbasic.org/live](https://jdbasic.org/live/index.html), no installation needed.
- **On Windows:** download a pack from [Releases](https://github.com/AtomiJD/jdBasic/releases/latest), unzip it and run `jdBasic.exe`. The packs differ in what they carry:

  | Pack | For |
  |---|---|
  | **vibe-game-pack** | games, 3D scenes, physics and the films |
  | **vb6** | Windows forms and compiling a script to a standalone `.exe` |
  | **mcp-native** | working with an AI agent, with the native compiler |
  | **core** | the MCP server alone, about 5 MB |

- **On Linux and macOS:** the same release has `jdbasic-linux-x64` and `jdbasic-macos-arm64` (interpreter, native compiler, graphics and ImGui). To build from source, see [doc/BUILD.md](doc/BUILD.md).

```basic
? PRINT "Hello, jdBasic!"
Hello, jdBasic!
? PRINT SUM(IOTA(100))
5050
? HELP "SORT"
```

> **First run on Windows:** the binaries are code-signed. SmartScreen may still
> warn about a certificate without a download history: click "More info", then
> "Run anyway", or tick **Unblock** in the properties of the `.zip` first.

After that, the [tour](doc/tour.md) goes from the first `PRINT` to a compiled
`.exe` in about fifteen minutes.

## I want to ...

| ... | Start here |
|---|---|
| learn the language | [The tour](doc/tour.md), then the [video lessons](https://www.youtube.com/playlist?list=PLowaSH4O3MGq-veO7qSIp-9EntEjY_iPZ) |
| look something up | [Language reference](doc/languages.md) (contents at the top, A-Z index at the end) or `HELP "name"` in the REPL |
| program together with an AI agent | [Programming with an AI agent](doc/guides/ai-mcp.md), [MCP server reference](doc/MCP.md) |
| write games and graphics | [Graphics and games](doc/guides/graphics-games.md), [sample gallery](jdb/README.md) |
| make 3D scenes and films | [3D scene reference](doc/languages.md#3d-scene-graph-scene) (with `PHYSICS`), [the films](jdb/films/), [3D demos](jdb/demos/gl/) |
| build desktop tools | [Desktop applications](doc/guides/gui.md): native Windows forms, ImGui or the terminal |
| turn a script into an .exe | [Compiling to a native .exe](doc/guides/native.md) |
| work with files, tables and dates | [Working with data](doc/guides/data.md), [array pipelines](doc/APL_pipeline.md), [vector and matrix cookbook](doc/howto-vector-matrix-data.md) |
| build a web app or an API | [Web development](doc/WebDev.md) |
| make music or process audio | [Sequencer](doc/SequencerHelp.md), [Audio FX](doc/AudioFX.md), [FX how-to](doc/HowTo-FX.md) |
| run local LLMs and ML models | [AI inside your program](doc/guides/ai-mcp.md#part-2-ai-inside-your-program), [AI and machine learning](doc/languages.md#ai--machine-learning) |
| script Godot 4 | [The Godot embed](embed/godot/README.md) |
| run it on a microcontroller | [jdBasic on a microcontroller](doc/guides/boards.md), [ESP32 bring-up](embedded/esp32/README.md) |
| reuse ready-made modules | [Module library](lib/README.md): 66 modules, from TESTKIT to XLSX |
| switch from Python | [Idioms from Python](doc/idioms-from-python.md) |
| build jdBasic or contribute | [Building from source](doc/BUILD.md), [CONTRIBUTING.md](CONTRIBUTING.md) |

All documentation, grouped by topic: [doc/README.md](doc/README.md).

## Gallery

<p align="center">
  <img src="doc/img/apple2.png" width="32%" alt="An Apple II emulator running Applesoft BASIC, itself written in jdBasic"/>
  <img src="doc/img/godot_rpg.jpg" width="32%" alt="A 3D RPG in Godot whose NPCs talk through a local LLM, scripted in jdBasic"/>
  <img src="doc/img/minicalc.png" width="32%" alt="Mini Calc, a spreadsheet with formulas in an ImGui window"/>
</p>
<p align="center">
  <img src="doc/img/sequencer_oscilloscope.png" width="32%" alt="The live music sequencer with an ImGui oscilloscope"/>
  <img src="doc/img/tui_minesweeper.png" width="32%" alt="Minesweeper in the terminal"/>
  <img src="doc/img/garden_dashboard.png" width="32%" alt="The scoring dashboard of a garden championship, with live standings"/>
</p>
<p align="center"><em>An Apple II emulator, a Godot RPG with LLM characters, a spreadsheet, a music sequencer, Minesweeper in the terminal and the scoring app of a garden championship, all written in jdBasic. The <a href="jdb/README.md">sample gallery</a> has hundreds of other programs.</em></p>

<details>
<summary><b>Feature list</b></summary>

- Bytecode compiler and VM with inline caches, opcode fusion and a refcounted value type
- APL-style vectorization: `SIN`, `+`, `*`, scatter/gather, `IOTA`, `REDUCE`, `SCAN`, `FILTER` and `SELECT` work on whole arrays
- Linear algebra and DSP based on Eigen: `SVD`, `QR`, `DET`, `EIG`, `FFT`/`IFFT`
- Native compiler via LLVM: `jdbasic -c program.jdb` writes a standalone `.exe`; it is always STRICT and EXPLICIT, so type errors stop the build
- SCENE, a 3D engine on OpenGL: shadows (soft, coloured, from point lights and in cascades), skeletons and clips, environment light, ambient occlusion, depth of field, glTF and KTX2, lines, points and instancing, a toon look with outlines
- PHYSICS with Jolt: rigid bodies, collisions and joints (hinge, slider, rope, spring)
- SDL3 2D graphics with sprites, tile maps and a batch plotter
- Dear ImGui for immediate-mode tools, native Win32 forms with a visual designer
- Music sequencer (`SOUND.*`) and an effect chain for guitar and synth
- llama.cpp for local LLMs, ONNX Runtime for ML models
- HTTP/HTTPS client and server, COM automation, serial I/O, SQLite
- Reactive variables (`->`), hot reload, a persistent workspace (`SAVEWS`/`LOADWS`)
- DAP debug adapter and a VS Code extension with lint, hover and the form designer
- MCP server (`jdbasic --mcp`) for Claude Code, Cursor, Cline and other MCP clients
- Godot 4 embed: a `.jdb` file is a Godot script, and `GDX.*` reaches nodes, physics, 3D and audio (experimental; [`godot/`](godot/) has four projects)
- Microcontroller ports of the interpreter (RP2350 on a PicoCalc, ESP32-S3 with a touch display, see [On a board](embedded/))
- A kernel target (`--target=kernel`): jdBasic OS boots on bare x86-64, with screen driver, editor, RAM disk, an interpreter and an x86-64 JIT all written in jdBasic ([Bare metal](embedded/kernel/README.md))
- A library of 66 modules written in jdBasic

The original v1 codebase is kept on the [`legacy-v1`](https://github.com/AtomiJD/jdBasic/tree/legacy-v1) branch.
</details>

<details>
<summary><b>Videos: the 14 lessons and the films</b></summary>

The **Train jdBasic** series goes from "Hello, World" to native compilation in
episodes of 5 to 10 minutes. The videos are produced by a jdBasic program that
handles voice, screen recording, FFmpeg and the upload, see [`jdb/tv/`](jdb/tv/).

| # | Lesson | Topic |
|---|---|---|
| 01 | [Hello jdBasic](https://youtu.be/4qvPFoqxPHE) | PRINT, DIM, basic types |
| 02 | [If and For](https://youtu.be/RTI-f9cHldI) | IF/ELSE, FOR/NEXT, FizzBuzz |
| 03 | [Arrays](https://youtu.be/V33CGCt1zB8) | Vector ops, broadcasting, reductions |
| 04 | [Strings](https://youtu.be/NUhdrMU9T9c) | Slice, search, SPLIT |
| 05 | [Functions and SUBs](https://youtu.be/_4Q7qR1sA3Q) | FUNC, SUB, recursion |
| 06 | [Maps](https://youtu.be/vp0tCYa6__A) | Key-value data |
| 07 | [INPUT and DO Loops](https://youtu.be/1Sd7jCzY8Zc) | User-driven programs |
| 08 | [File I/O](https://youtu.be/gbFvgqIYNMM) | TXTWRITER, TXTREADER$ |
| 09 | [Graphics](https://youtu.be/qtBCNaVaRLA) | SCREEN, shapes, colours |
| 10 | [Modules](https://youtu.be/fg0ib3SgGio) | EXPORT, IMPORT, code reuse |
| 11 | [REPL Workflow](https://youtu.be/Noa4mqwEZ5w) | PRETTY, LINT, SAVEWS |
| 12 | [Higher-Order Functions](https://youtu.be/WPpzO0tHJNE) | SELECT, FILTER, REDUCE, lambdas |
| 13 | [HTTP and JSON](https://youtu.be/ecq8uZHAV7U) | Talk to the web |
| 14 | [Native Compilation](https://youtu.be/4DlthnUo56w) | Compile to .exe with `jdbasic -c` |

The films, each one jdBasic program written by Claude and rendered by `SCENE`:

| Film | What it is |
|---|---|
| [Door 24](https://youtu.be/xAWiIw8FrX4) | an Advent calendar opens on a snowed-in city of computer parts, to Jingle Bells from the sequencer |
| [Art Forms in Nature](https://youtu.be/LpprGtJNG1U) | five plates after Ernst Haeckel lift off the paper into a sea of line creatures |
</details>

<details>
<summary><b>Project layout</b></summary>

```
src/        interpreter, compiler, VM (vm.cpp + vm_builtins_*.cpp), runtime modules
lib/        the module library, written in jdBasic (lib/README.md)
jdb/        example programs, start at jdb/README.md
doc/        documentation (doc/README.md), screenshots in doc/img/
tests/      regression bank; tests/gate/ holds the pre-commit gate
embedded/   microcontroller ports (RP2350/PicoCalc, ESP32-S3) and bare metal
embed/      the Godot 4 GDExtension;  godot/ has the Godot projects
selfhost/   jdbc, a jdBasic compiler written in jdBasic (deprecated)
wasm/       the browser build behind jdbasic.org/live
fluppi/     "Vallys Reise", a top-down RPG
tools/      helper scripts (doc index, doc examples, syntax highlighting, ...)
bridges/    optional native bridges;  modules/  modules IMPORT finds by name
vscode_extension/  the VS Code extension (.vsix)
libs/       vendored third-party sources; SDL3, LLVM and the rest per doc/BUILD.md
```
</details>

## Contributing

Bug reports, ideas and code are welcome. [CONTRIBUTING.md](CONTRIBUTING.md)
describes the build, the conventions and the pre-commit gate: four suites that
must report `0 failed` in the interpreter and, for compiler changes, also as
native programs. The test bank is described in [tests/README.md](tests/README.md).

## License

MIT, see [LICENSE.txt](LICENSE.txt). Third-party components are listed in [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt).
