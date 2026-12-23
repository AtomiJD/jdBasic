# endlos

A 3D game core in jdBasic on SCENE, PHYSICS and TAPE: clear or fill a field
by hand, earn money, then build a factory that does the work. A task is one
JSON file; no module names a task or a material.

This is a finished example. The project is not developed further; what was
still planned is in `PLAN.md` (German) and `OFFEN.md`.

## Start

It needs a jdBasic build with OPENGL and JOLT. Sound needs MINIAUDIO and is
left out without it.

```
cd jdb/endlos
jdBasic main.jdb                                    the first campaign task
jdBasic main.jdb tasks/campaign/camp-02.json
jdBasic main.jdb tasks/showcase-snow.json stills out_folder
```

| Input | Action |
| --- | --- |
| W A S D, arrow keys or right mouse button | walk, look |
| Left Shift, Space | run, jump |
| Left mouse button | use the tool, in build mode place a part |
| B, R, X | build mode, rotate, remove |
| U, V, F | shop, change the view, overview |
| Escape | back, pause |

A gamepad works too. `settings.json` beside `main.jdb` changes the bindings.
The texts of the game are German.

## Where things are

| Path | Content |
| --- | --- |
| `modules/` | the game, one module per job; `CONTRACT.md` describes the interfaces |
| `tasks/` | the campaign, generated tasks and test tasks |
| `tools/` | check, measure and generate tasks; `README_TASKS.md` explains the format |
| `assets/` | models, textures, fonts and the scripts that made them (Blender for the models) |
| `tests/` | `jdBasic tests/run_all.jdb` runs them without a window |

`tests/run_all.jdb`, four tests and `tools/gensweep.jdb` start jdBasic through
the constant `RUNTIME` or `JDB$` at their top: set it to your own installation.

`tests/make_gen_refs.jdb` writes reference pictures to `tests/ref/`. The
accepted ones are not part of the checkout, they are in commit `3ea84ac0`.
