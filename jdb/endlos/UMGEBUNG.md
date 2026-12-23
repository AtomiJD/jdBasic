# Environment (phase 0)

Checked 2026-12-08 on Windows 11, repository at commit bcc470cd, branch `feat/endlos`.

## jdBasic

| Where | Version | Features |
| --- | --- | --- |
| `build/jdBasic.exe`, `build_test/jdBasic.exe` | v1.4 (Build 0, dev) | COM, HTTP, NET, Serial, GFX, ImGui, Forms, GL3.3, Jolt, MCP, NativeC |
| `D:/usr/bin/jdbasic/current` (MCP server) | v1.4-dev-bcc470cd, full pack | COM, HTTP, NET, Serial, GFX, ImGui, Forms, GL3.3, Jolt, MiniAudio, FX, MIDI, ONNX, LLM, MCP, SQLite, Python, NativeC, FTXUI, TUI |

Build flags of `build/`: `HTTP NET COM GFX IMGUI NATIVEC MCPSERVER FORMS SERIAL OPENGL JOLT`.
`jdbasic_default.ttf` lies beside both executables.

The MCP server runs `D:/usr/bin/jdbasic/current/jdBasic.exe`; `current` is a
junction to the installed version folder. Its working directory is the
repository `D:/usr/dev/cc`, not the install folder.

## Assumptions

| Assumption | Result |
| --- | --- |
| Session in the jdBasic repo, MCP and skills present | `jdb_eval` gives 210 for `SUM(IOTA(20))`; skills `jdbwrite`, `jdbeyes`, `jdbbuild` (repo) and `jdtrakr` (user) are present |
| Build has 3D and physics | `OS.FEATURE("OPENGL")` and `OS.FEATURE("JOLT")` are `TRUE` in the MCP VM and in `build/jdBasic.exe` |
| Pictures without a window | `SCENE.SNAPSHOT` writes a correct PNG of a cube to an absolute path, checked by eye |
| Library reachable | `IMPORT TESTKIT, PLAYTEST, SCHEMA` works without `JDBASIC_PATH` |
| Input can be played in | `TAPE.BOT`, `TAPE.KEY`, `TAPE.FRAME` run without a window: 10 of 10 frames see the held key, scene clock 0.1667 after 10 frames |
| Tickets reachable | `/api/me` answers 200 with the key from `~/.jdtrakr_key`; epic #1545 and tickets #1546 (phase 0) to #1559 (phase 13) are in project `jd3d`, chained by `blocked_by` |
| Branch present | `feat/endlos` exists |
| Single player, interpreted | no check needed |

## Extra checks

| Check | Result |
| --- | --- |
| `PHYSICS.FIGURE` with `"walk": [3, 0, 0]` on a static box floor, `PHYSICS.STEP(120)` | position `[6.000005, 0, 0]` |
| `"label"` in the world and as a child of the camera | both drawn with the default font, the camera child stands in front of the scene as a HUD; `SCENE.STATS` 0 warnings, 3 draw calls |
| `SCENE.STATS` after the probes | `"warning_count"` 0 |

Not checked yet: a `"label"` beside an executable without `jdbasic_default.ttf`
(the reference says it draws nothing and warns in `SCENE.STATS`).
