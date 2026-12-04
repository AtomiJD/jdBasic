# PLAYTEST: bots and checks for a program that takes its input through TAPE

A test cannot play. PLAYTEST lets it say which key is down in which
frame (a plan), feeds that to `TAPE` frame by frame, and collects what
was checked on the way: values that must stay inside a range in every
frame, numbers of `SCENE.STATS` that must stay under a budget, and
plain checks on the end state.

Needs a build with OPENGL (`TAPE`). The `OS_` calls press real keys
and move the real mouse and work on Windows only.

Stands in for: the input bots of a game engine's test runner.

## Quick start

```basic
IMPORT PLAYTEST

DIM plan AS ARRAY = PLAYTEST.HOLD(PLAYTEST.PLAN(), "Right", 1, 120)
plan = PLAYTEST.TAP(plan, "Space", 60)
DIM run AS MAP = PLAYTEST.START()
DIM x AS DOUBLE = 0
TAPE.BOT()
DO WHILE PLAYTEST.ADVANCE(plan)
    IF GFX.KEYSTATE("Right") THEN x = x + 0.05
    run = PLAYTEST.WATCH(run, "stays on the board", x, 0, 10)
LOOP
TAPE.STOP()
run = PLAYTEST.CHECK(run, "reached the goal", x > 5.9)
PRINT PLAYTEST.REPORT$(run)
```

## Plans

A plan is an array; every call answers the plan with its entries added
and leaves the plan it was given as it was. Frames count from 1, as
`TAPE.FRAME` does.

| Call | Meaning |
| :--- | :--- |
| `PLAYTEST.PLAN()` | an empty plan |
| `PLAYTEST.HOLD(plan, key$, first, last)` | the key is down in the frames `first` to `last` |
| `PLAYTEST.TAP(plan, key$, frame)` | the key is down in that one frame |
| `PLAYTEST.CLICK(plan, button, x, y, frame)` | the mouse goes to `x`, `y` and the button is down in that one frame |
| `PLAYTEST.LAST(plan)` | the last frame in which the plan has a key or button down, 0 for an empty plan |
| `PLAYTEST.FEED(plan, frame)` | feeds what the plan has for `frame` (`TAPE.KEY`, `TAPE.MOUSE`, `TAPE.BUTTON`); call it before the `TAPE.FRAME()` that begins that frame |
| `PLAYTEST.ADVANCE(plan)` | feeds the next frame and begins it with `TAPE.FRAME()`; answers what that answered |

`PLAYTEST.ADVANCE` answers `FALSE` without beginning a frame once the
frame after `LAST(plan)` was made, the frame in which the last key is
let go: a plan whose last key is down until frame 120 makes 121 frames.
In a replay it feeds nothing and answers what `TAPE.FRAME()` answers.
A key name is checked by `TAPE.KEY` when the frame is fed, not when the
plan is made.

## Checks

A run is a map; every call answers the run with the result added.

| Call | Meaning |
| :--- | :--- |
| `PLAYTEST.START()` | a new run: `"passed"` 0, `"failed"` 0, `"failures"` an empty array |
| `PLAYTEST.CHECK(run, name$, ok)` | one check: passed when `ok` is `TRUE`, else failed with `name$` among the failures |
| `PLAYTEST.WATCH(run, name$, value, lo, hi)` | a value that must be from `lo` to `hi` in every frame it is called; all calls with one name count as one check |
| `PLAYTEST.BUDGET(run, stats, limits)` | one check per key of `limits`: the number of that name in `stats` (the map of `SCENE.STATS`) may not be above it |
| `PLAYTEST.REPORT$(run)` | a line `FAIL: ...` per failure, then `RESULTS: n passed, m failed` |

A watch passes while its value stays inside. The first call that finds
it outside turns it into a failure whose text is the name, the value
and the frame (`name: 4 in frame 5`); later calls with that name change
nothing. A budget's failure names the key, the number and the limit
(`budget triangles: 1200 of 1000`); a key the stats do not have fails
as `budget lights: not in the stats`. Frame time depends on the
machine: measure it with `TICK()` and give it to `CHECK` or `WATCH`
with a limit that suits the machine.

## Real keys and mouse

For the one test that must go through the window: `PLAYTEST.OS_KEY(vk,
down)` presses or lets go a key of the real keyboard by its Windows
virtual key code (1 to 254; 39 is Right, 32 is Space),
`PLAYTEST.OS_MOUSE(x, y)` puts the real mouse at a place of the screen
in pixels, `PLAYTEST.OS_BUTTON(button, down)` presses or lets go its
left (1) or right (3) button. They act on whatever window has the
focus, so such a test takes the keyboard and the mouse away from the
person at the machine while it runs; no test of the gate uses them.

## Errors

Every error starts with `PLAYTEST.` and the name of the call: a frame
that is not a whole number from 1, a last frame before the first, an
empty key name, a button outside 1 to 5 in `CLICK`, `ADVANCE` without a
tape mode, and the `OS_` calls on another system than Windows or with a
key code outside 1 to 254 or a button other than 1 and 3.

## Files

- `lib/playtest.jdb` - the module
- `tests/jdlibs/playtest_selftest.jdb` - its test
