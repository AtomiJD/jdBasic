# Door 24 - what every part of the film agrees on

Read `SCREENPLAY.md` first. This file is the contract between the modules.

## The bar a film is judged by

- jdBasic renders it live, 1920x1080, 60 fps as the limit. The budget is to
  be spent: a sparse scene has failed, a late frame has failed too.
- "Not average, but what nobody has seen." Details, character, ideas.
- Every shot must hold up as a still, also close up.
- Everything is a pure function of the bar position. No state that depends
  on which frames were drawn: `FRAME(rig, 37.25)` gives the same picture
  whatever was drawn before.

## Space

- 1 unit = 1 m, y is up. Main Street runs along -z from z = 0 to z = -72,
  9 m wide (x from -4.5 to 4.5), the ground is y = 0.
- The calendar stands at z = +30, its lower edge at y = 16, facing +z. The
  camera flies through door 24 at about 0, 18.4, 30 and comes down into the
  street.
- Left of the street is x < 0 (looking toward -z it is on the left hand).
- Places: RAM Row, shop fronts at x = -4.5, z from -8 to -34 (the shop she
  stops at is at z = -32). Capacitor Towers on the right, x >= 5.5, z from
  -4 to -30. Transistor Square, z from -34 to -44, opening to the right up to
  x = 12, the great tree at x = 5, z = -38. GPU Carousel on the left,
  x from -16 to -7, z from -56 to -46. CPU Cathedral on the right at x = 13,
  z = -50. The sign hangs at z = -62 between two capacitor towers at
  x = -5.5 and x = 5.5, 5.5 m above the street. The street goes on to
  z = -90; the edge of the board with its connector "mountains" is at
  z = -110.
- Atomia is 1.55 m tall. `BEAT.HER_Z(bar)` and `BEAT.HER_X(bar)` say where
  she is. Keep the street itself free from x = -3.5 to 3.5.

## Time

`beat.jdb` (module `BEAT`): `TEMPO`, `BARS`, `SECTION$(bar)`,
`PULSE(bar, per_bar, sharp)`, `KICK(bar)`, `KICK_LEVEL(bar)`,
`LIT(bar, z)`, `HER_Z(bar)`, `HER_X(bar)`. Bars count from 0 here; the
screenplay's bar n begins at n - 1.

## A module

```
EXPORT MODULE NAME
IMPORT BEAT
EXPORT FUNC BUILD(parent AS INTEGER) AS MAP      ' makes everything, once
EXPORT SUB FRAME(rig AS MAP, bar AS DOUBLE)      ' the picture at a bar
```

- `BUILD` adds everything below one group node that it adds to `parent`,
  and returns a map with that node as `"root"`.
- No lights of the scene, no camera, no fog, no background in a module: the
  film owns those (a blue moon light from the upper right front, a soft sky
  light, tone mapping "aces", bloom on everything emissive above 1). A module
  glows through `"emissive"` and `"emissiveintensity"`; things that are
  switched by the song are instanced meshes with `"instancecolors"` on a
  `"basic"` material, or emissive materials whose intensity FRAME sets.
- Many things of one kind are ONE instanced mesh (`"instances"`, n x 9, and
  `"instancecolors"`), rewritten per frame with vector math, never in a FOR
  loop over the instances.
- The look is drawn, not plastic: material `"toon"` (steps 2, a `shadecolor`
  that is a darker and more violet version of the colour), and on the few
  large shapes near the street an `"outline"` of 1.2 to 1.6 px in a dark
  violet. Look at `jdb/films/cast/atomia.jdb` for how the figure does it.
- Snow lies on everything: caps on roofs and tops, a white rim on ledges.
- Budget per module: stated in its brief. Measure with `SCENE.STATS()`
  (draw_calls, triangles, warnings must be empty) and time `FRAME`.

## Rules of the code

- jdBasic only. `OPTION "EXPLICIT"` in scripts, every DIM with `AS`.
  Read `.claude/skills/jdbwrite/SKILL.md` before writing, and
  `.claude/skills/jdfilm/SKILL.md` for the engine recipes. The reference of
  SCENE is in `doc/languages.md` (search for "SCENE.CREATE"); if a property
  is not written there, it does not exist. Try a builtin before building on it.
- Never use the name of a builtin as an identifier (hit so far: BAND, SECOND,
  PLACE, PUSH, SLICE, CHUNK, ROUND, SHIFT, DROP, SIGN, LONG, MID, COUNT, DAY,
  STEP, LINE, TICK, VAL, SORT, MAP, STRING).
- Source is English only. Comments say what the code does, nothing else: no
  history, no names of people. No em-dash anywhere.
- Build arrays with ZEROS and fill them by index; APPEND in a loop is slow.
- Run with `build/jdBasic.exe` from the repository root
  (`D:\usr\dev\cc-scene`). Do NOT build the exe, do not touch `src/`, do not
  commit, do not open a window, do not play sound: verify with
  `SCENE.SNAPSHOT(scene, camera, path$, w, h)` into `tmp/advent/<module>/`
  and look at the pictures with the Read tool. A run that exits 0 proves
  nothing about the picture.
- Write only your own files in `jdb/films/advent/`. A probe script of your
  own (`<module>_probe.jdb`) may stay.
- If a hook or a permission stops you, do not work around it: say so in the
  report.

## The report

What was built, the numbers (draw calls, triangles, ms per FRAME, warnings),
which stills you looked at and what you saw in them, what is weak, what was
not checked, and every engine gap you met.
