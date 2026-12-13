# endlos - module contract

The binding interface between the modules of the core. PLAN.md says what the
weekend must reach; this file says how the pieces fit, so that four people can
build them at the same time. PLAN.md wins on scope and on every acceptance
criterion; this file fixes the interfaces. Where this file goes beyond the
plan, the point is listed in `OFFEN.md` under "Questions for the owner".

A module owner may ADD exports. Changing or removing an export listed here is
a contract change: write it into `OFFEN.md` under "Contract changes" with the
reason, so the other owners see it.

## Runtime and how to run

- Runtime: `D:/usr/bin/jdbasic/current/jdBasic.exe` (installed Build 133, full
  pack). It is the only exe with `GL3.3` and `Jolt`. `build/` and `build_test/`
  have neither. Call it `$JDB` below.
- Every program runs with the working directory `jdb/endlos/`, so `IMPORT EKX`
  finds `modules/ekx.jdb` (search place 3) from any script, also from
  `tests/`: `cd jdb/endlos && $JDB tests/test_field.jdb`.
- Library modules used: `TESTKIT`, `PLAYTEST`, `SCHEMA` (shipped in the
  installation's `lib/`).
- Do not use the jdBasic MCP server (`jdb_eval`, `jdb_doc`, ...) from an agent:
  it is one shared VM. Look builtins up in `D:/usr/dev/cc/doc/signatures.md`
  and `D:/usr/dev/cc/doc/languages.md`, probe them with a throwaway script
  run by `$JDB`, lint with `$JDB --lint file.jdb`.
- Throwaway probes go to `tests/out/` (ignored by the commit), never into
  `modules/` or `tests/`.

## Files and owners

| Path | Owner |
| --- | --- |
| `modules/ektask.jdb`, `modules/ekfield.jdb`, `modules/ekecon.jdb`, `tasks/*.json`, `tests/test_task.jdb`, `tests/test_field.jdb`, `tests/test_econ.jdb`, `tests/bad/*.json` | field |
| `modules/ekfab.jdb`, `modules/ekbuild.jdb`, `tests/test_fab.jdb`, `tests/test_build.jdb` | factory |
| `modules/ekcmd.jdb`, `modules/eksave.jdb`, `modules/ekinput.jdb`, `tests/test_cmd.jdb`, `tests/test_save.jdb`, `tests/test_input.jdb` | rules |
| `modules/ekhud.jdb` | factory (since round 3) |
| `modules/ekwalk.jdb`, `modules/ekview.jdb`, `modules/ekdepot.jdb`, `modules/ekmodel.jdb`, `modules/ekloop.jdb`, `main.jdb`, `tests/test_view*.jdb`, `tests/bot_*.jdb`, `tests/ref/*` | view |
| `tests/run_all.jdb`, `OFFEN.md`, `README.md`, this file | lead |

Nobody edits a file of another owner. A module another owner writes and
that is not there yet is replaced, for one's own tests only, by a double in
`tests/doubles/ekx.jdb` with the same exports. Tests that need doubles run
with `JDBASIC_PATH` set to that folder: it is search place 4, so once the
real module sits in `modules/` (place 3) it wins and the double is passed
over with one warning line on stderr. Doubles are deleted after the merge.

## Coordinates

- World: y is up, the ground is the plane y = 0, x to the right, z towards the
  viewer. Units are metres, seconds, degrees in the data and radians in code.
- Field: `nx` x `nz` cells of `cell_size` metres, centred on the world origin
  unless the task gives `field.origin: [x0, z0]` (the corner at the lowest x
  and z). Cell `(i, j)` covers x in `[x0 + i*cs, x0 + (i+1)*cs)` and z in
  `[z0 + j*cs, z0 + (j+1)*cs)`. Arrays of the field have the shape `[nx, nz]`
  and are read `a[i, j]`.
- Build grid: cells of 1 m over the field rectangle plus `build.margin` metres
  on every side (default 6). Cell `(u, v)` has its lower corner at
  `(bx0 + u, bz0 + v)`; `EKBUILD.ORIGIN()` returns `[bx0, bz0]` and
  `EKBUILD.SIZE()` `[nu, nv]`.
- Rotation `rot` is 0..3. The flow direction of a part at `rot` is
  `[[1, 0], [0, 1], [-1, 0], [0, -1]][rot]` in `(u, v)`; yaw for drawing is
  `-rot * 90` degrees about +y (rot 0 faces +x).

## State and determinism

- All game state lives in the seven state modules as numbers, strings,
  arrays and maps. No handle of SCENE, PHYSICS or TAPE ever enters them, and
  they call nothing of SCENE, PHYSICS, TAPE, GFX or GL.
- Time is a frame number. One frame is `DT = 1/60` s. State modules never read
  a clock; they get `dt` or the frame number passed in.
- Randomness only from `RNG.NEW(seed)`; never `RND` or `RANDOM` in state.
- Every state module exports `SNAPSHOT() AS MAP` (a deep copy of its whole
  state, JSON-safe) and `RESTORE(s AS MAP)`. `EKSAVE` and the replay test are
  built on these two.
- `EKCMD` is the only caller of a state-changing export. Logic tests may call
  the module directly to test it; game code never does.

## Materials and loads

`nm` materials in task order. A **load** is an array of `nm` doubles: units of
each material. The player's inventory, every factory buffer and every belt
segment hold loads. Capacity limits apply to `SUM(load)`.

Each material has `units` (default 1): how many field units one unit of it
stands for. A compactor turns `ratio` units of its input into one unit of
its output, so the output material's `units` must equal `ratio` times the
input's (`EKTASK.CHECK` refuses a task where it does not). Conservation is
always counted in field units: `DOT(load, units)`.

**Value progression.** Compacting pays: a raw unit is worth `value`, a
compacted unit more than the raw units it was made of. It is data, never
code:

- `economy.tier_bonus` (default 1.5): the factor a compaction step adds.
- A material that is the output of a compactor may leave out `value`; it is
  then derived as `value(input) * ratio * tier_bonus`. A compactor's own
  `bonus` overrides `tier_bonus` for its step. Chains work the same way
  (dust -> bale -> block gives tier 0, 1, 2), and EKTASK resolves them in
  dependency order and refuses a cycle.
- A material that states `value` keeps it. EKTASK refuses a task where a
  compacted unit is worth less than the raw units it consumes, since
  compacting would lose money (`materials[2].value: below ratio x input value`).
- `EKTASK.LOAD` writes the resolved `value` and `tier` into every material,
  so EKECON and the HUD read only those.
- Upgrades may raise values through `sets` paths (`"materials.bale.value"`,
  `"economy.tier_bonus"`); EKECON then re-derives the dependent values.
- The same values pay in both modes: clear pays the units handed in, fill
  pays the units placed since the last settle. The sum of field, every
inventory, the factory (`EKFAB.TOTAL`) and everything paid at depots
(`EKECON.STATS{"delivered"}`) is constant in field units for the whole game.

## EKTASK (field owner)

```
EKTASK.LOAD(path$) AS MAP          {"ok": TRUE, "task": t} or {"ok": FALSE, "error": "field.cells: must be two integers >= 2"}
EKTASK.CHECK(t AS MAP) AS STRING   "" when valid, else the first error as "block.field: reason"
EKTASK.MATERIAL_INDEX(t, id$) AS INTEGER   -1 when absent
EKTASK.PART(t, id$) AS MAP         the catalog entry, {} when absent
EKTASK.REACH_LIMIT() AS DOUBLE     the most a collector's reach may be, metres
EKTASK.UPGRADE(t, id$) AS MAP      {} when absent
```

`LOAD` fills defaults so that callers never test for a missing optional block:
`parts`, `upgrades`, `prebuilt` become `[]`, `rule` `""`, `refund` 0.5,
`build` `{"margin": 6}`, `field.origin` the centred corner. The task schema is
PLAN.md "Aufgaben-Datensatz" plus the additions here and in the "Data set
additions" section below.

## EKFIELD (field owner)

The mode (`"clear"` / `"fill"`) is read nowhere outside EKFIELD.

```
EKFIELD.INIT(t AS MAP)
EKFIELD.DIMS() AS ARRAY            [nx, nz, cell_size, x0, z0]
EKFIELD.AMOUNT() AS ARRAY          [nx, nz], a copy
EKFIELD.TARGET() AS ARRAY          [nx, nz], a copy
EKFIELD.HEIGHTS() AS ARRAY         [nx, nz] heights in metres for drawing (what EKVIEW shows)
EKFIELD.CELL_AT(x, z) AS ARRAY     [i, j], [-1, -1] outside
EKFIELD.PROGRESS() AS DOUBLE       0..1 as PLAN.md defines it
EKFIELD.VERSION() AS INTEGER       grows by one on every change of AMOUNT; EKVIEW redraws only on change
EKFIELD.WORK(x, z, radius, rate_dt, load AS ARRAY, cap) AS ARRAY
EKFIELD.SETTLE_FOR(carrier$, load AS ARRAY, cap) AS MAP
EKFIELD.SPILL(x, z, load AS ARRAY)  puts a load back into the field around a point (removed machines)
EKFIELD.UNITS() AS ARRAY            field units per unit of each material
EKFIELD.DIRTIEST(x, z, reach) AS ARRAY   centre [x, z] of the cell in reach furthest from its target, [] when none is off target
EKFIELD.SNAPSHOT() AS MAP  /  EKFIELD.RESTORE(s AS MAP)
```

- `WORK` moves the field towards `target` inside the circle, by at most
  `rate_dt` units in total, and returns the new load. Clear: takes from the
  field into the load, split by `share`, never above `cap`. Fill: puts from
  the load into the field, in proportion to the load, never below zero. Total
  units over field plus load are conserved exactly (to 1e-9).
- `SETTLE` is what a depot does to a load. It returns
  `{"load": new_load, "paid": units_paid_per_material}`. Clear: the load is
  handed in and paid. Fill: the load is filled up to `cap` from the depot's
  stock (the task's `materials[k].share`) and what was placed in the field
  since the last settle is paid; EKFIELD keeps that count per carrier, so
  the call is `EKFIELD.SETTLE_FOR(carrier$, load, cap)` with the carrier id
  (`"p0"`, `"st17"`). The fill payout is not in PLAN.md and is listed as a
  question for the owner.
- Money is never computed in EKFIELD; `paid` is units, EKECON prices them.

## EKECON (field owner)

```
EKECON.INIT(t AS MAP)
EKECON.MONEY() AS DOUBLE
EKECON.EARN(paid AS ARRAY) AS DOUBLE        adds sum(paid * value), returns the amount
EKECON.CAN_PAY(price) AS INTEGER
EKECON.PAY(price) AS INTEGER                 FALSE and no change when short
EKECON.REFUND(amount)                        credits money from a removed part; booked as "refunded" in STATS, never as negative spending
EKECON.OWNED(upgrade_id$) AS INTEGER
EKECON.BUY(upgrade_id$) AS STRING            "" or the reason ("price", "requires up-broom", "owned")
EKECON.TOOL(player) AS MAP                   {"radius", "rate", "capacity", "name"} after upgrades
EKECON.INVENTORY(player) AS ARRAY            the load of the player
EKECON.SET_INVENTORY(player, load AS ARRAY)
EKECON.UNLOCKED(part_id$) AS INTEGER
EKECON.PART(part_id$) AS MAP                 the catalog entry after upgrades; the factory reads only this
EKECON.STATS() AS MAP                        earned, spent, delivered units per material
EKECON.SNAPSHOT() AS MAP  /  EKECON.RESTORE(s AS MAP)
```

Upgrades apply `sets` as paths (`"tool.radius"`) onto a per-world copy of the
task values; a path that names a part (`"parts.collector.rate"`) changes the
catalog entry the factory reads through `EKECON.PART(id$)`.

## EKFAB (factory owner)

```
EKFAB.INIT(t AS MAP)
EKFAB.ADD_STATION(st AS MAP) AS INTEGER      called by EKBUILD; returns the station id
EKFAB.REMOVE_STATION(id) AS ARRAY            returns the load it held (refunded to the world, see below)
EKFAB.SET_LINKS(links AS ARRAY)               [[from_id, port$, to_id], ...] rebuilt by EKBUILD after every build or remove
EKFAB.ADVANCE(dt) AS MAP                      one tick (STEP is a keyword); returns {"paid": units per material at depots, "moved": units}
EKFAB.GOODS() AS ARRAY                        [n, 5] rows x, y, z, material index, size for drawing items on belts
EKFAB.STATIONS() AS ARRAY                     maps: id, kind, buffer loads, busy 0..1, blocked flag
EKFAB.TOTAL() AS ARRAY                        load held by the whole factory (conservation tests)
EKFAB.SNAPSHOT() AS MAP  /  EKFAB.RESTORE(s AS MAP)
```

Stations: `collector`, `belt` (one strand = one station, a shift register of
segments), `sorter` (ports `"out"` straight and `"side"`), `compactor`,
`depot` (from the task, added by EKFAB.INIT, never built or removed). A
collector calls `EKFIELD.WORK`; a depot calls `EKFIELD.SETTLE_FOR`. A full
target stops a belt, and the jam propagates back by itself. A removed
station's held load is not lost: `EKBUILD.REMOVE` returns it, and `EKCMD`
adds it to the removing player's inventory up to capacity and hands the rest
to `EKFIELD.SPILL` at the part's centre (conservation holds).

A collector whose part gives `reach` works at a nozzle, not at its station.
When its circle has nothing left it moves the nozzle to
`EKFIELD.DIRTIEST` within `reach` of the station, and looks again after 1 s
when nothing is in reach. `EKFAB.STATUS(id)` gives `"nozzle"` as `[x, z]`
for every collector: the station's centre until the nozzle has moved, and
always for a collector without `reach`, whose snapshot is what it was
before. The view draws a hose only to a nozzle that has left its station.

## EKBUILD (factory owner)

```
EKBUILD.INIT(t AS MAP)
EKBUILD.ORIGIN() AS ARRAY  /  EKBUILD.SIZE() AS ARRAY
EKBUILD.CELL_AT(x, z) AS ARRAY                [u, v] or [-1, -1]
EKBUILD.CHECK(part_id$, u, v, rot) AS STRING  "" when it may be built here, else the reason: "occupied", "outside", "depot", "locked", "money"
EKBUILD.BUILD(part_id$, u, v, rot) AS INTEGER the part id or -1; pays through EKECON, adds stations, relinks
EKBUILD.REMOVE(u, v) AS MAP                   {"ok": bool, "load": held load, "x", "z": centre}; refunds `refund` * price
EKBUILD.SNAPSHOT() AS MAP  /  EKBUILD.RESTORE(s AS MAP)
EKBUILD.REFRESH()                              re-reads EKECON.PART for every built part; EKCMD calls it after an accepted buy
EKBUILD.BUILD_FREE(part_id$, u, v, rot) AS INTEGER   prebuilt parts: no unlock, no money, refund 0
EKBUILD.PARTS() AS ARRAY                       maps: id, part, kind, u, v, rot, cells [[u, v], ...], center [x, z], station
EKBUILD.FOOTPRINT(part_id$, u, v, rot) AS ARRAY  the cells a part would cover (for the preview)
EKBUILD.STRANDS() AS ARRAY                     belt strands: maps with station id and the ordered cells
```

Belt pieces next to each other that point on into each other form one strand.
Removing a piece in the middle splits it. An output side with a belt start or
an input side in front of it connects by itself.

## EKCMD (rules owner)

The only place that changes state.

```
EKCMD.INIT(t AS MAP, players)                 inits every state module in order TASK, FIELD, ECON, FAB, BUILD, then applies `prebuilt` as build commands of player -1 (through EKBUILD.BUILD_FREE)
EKCMD.APPLY(c AS MAP) AS STRING               "" or the reason it was refused; appends accepted commands to the log
EKCMD.TICK(frame)                              the world's own step: EKFAB.ADVANCE, then EARN of its paid units
EKCMD.LOG() AS ARRAY                           every accepted command in order
EKCMD.REPLAY(t AS MAP, players, log AS ARRAY, last_frame)   INIT then every command and every TICK up to last_frame
EKCMD.PLAYER(p) AS MAP                         pos [x, y, z], yaw, pitch, tool, inventory
EKCMD.WORLD_HASH() AS STRING                   a hash over all SNAPSHOTs (CODEC.SHA256$ of their JSON); equal states give equal hashes
```

Commands are maps with `"cmd"`, `"player"` and `"frame"` and:

| cmd | fields | effect |
| --- | --- | --- |
| `walk` | `pos [x, y, z]`, `yaw`, `pitch` (radians) | records the pose the figure reached after physics; the loop sends it every frame the pose changed |
| `use_tool` | `x`, `z` (the aimed ground point) | `EKFIELD.WORK` with the player's tool, `rate * DT`, inventory as load; refused when farther than `reach` (task `tool.reach`, default 3 m) from the player |
| `deliver` | `depot` (id) | `SETTLE_FOR("p<player>")` on the player's inventory, `EARN` the paid units; refused when the player is not inside the depot zone (checked against the recorded pose, not against physics). The loop sends it when the depot's sensor zone reports the figure, as PLAN.md phase 6 describes: walking in is delivering |
| `buy` | `upgrade` | `EKECON.BUY` |
| `build` | `part`, `u`, `v`, `rot` | `EKBUILD.BUILD` |
| `remove` | `u`, `v` | `EKBUILD.REMOVE`, then the held load to the player and `SPILL` |

These are PLAN.md's six commands. The view (worker or tool), build mode,
selected part and rotation are presentation state of the player, kept in
EKINPUT, not game state, and not in the hash.

Applying the log of a run to a fresh `INIT` with the same task gives the same
`WORLD_HASH` (phase 1 acceptance).

## EKINPUT (rules owner)

Reads keys and mouse through TAPE (the only module that does), keeps the
per-player UI state (build mode, selected part, rotation, held buttons) and
returns the commands of this frame plus the movement intent:

```
EKINPUT.INIT(t AS MAP)
EKINPUT.POLL(frame, player, aim AS MAP) AS MAP
    aim: {"hit": bool, "x", "z", "u", "v"} from the view's pick at the screen centre
    returns {"intent": {"forward", "strafe", "turn", "tilt", "jump", "run"}, "commands": [...], "ui": {"build_mode", "part", "rot", "view"}}
    intent.turn and intent.tilt are radians for this frame: turn > 0 turns right (yaw decreases,
    with forward = [-SIN(yaw), -COS(yaw)]), tilt > 0 looks up. EKWALK adds them as they are.
    forward and strafe are -1..1, run is 0 or 1.
```

Keys (PLAN.md): WASD move, arrow keys and dragging with the right button turn,
left button uses the tool or, in build mode, builds, `B` build mode, `1`..`9`
part, `R` rotate, `X` remove, `V` view, `U` opens the shop overlay and the
digits there buy. Shift runs. Delivering needs no key (see `deliver`).

## EKSAVE (rules owner)

```
EKSAVE.WRITE(path$) AS INTEGER     every SNAPSHOT plus the log and the frame, as JSON
EKSAVE.READ(path$) AS INTEGER      RESTOREs all; the game continues from the frame saved
```

## View side (view owner)

`EKWALK`, `EKVIEW`, `EKDEPOT`, `EKHUD`, `EKMODEL` and `EKLOOP` read the state
through the exports above and draw it. They decide nothing. `EKVIEW` first
builds plain drawing data (rows of nine numbers and a tint per instance,
vertices and indices per geometry) and only then hands it to SCENE.
`EKLOOP.RUN(task_path$, mode$, opts AS MAP)` runs the game: mode `"play"`
records with a window, `"bot"` plays a TAPE plan headless, `"stills"` writes
snapshots. Frame order: TAPE.FRAME, EKINPUT.POLL, intent to figure,
PHYSICS.STEP, `walk` command from the figure pose, the other commands,
EKCMD.TICK, view update, draw.

## Data set additions

On top of PLAN.md's example:

- `tool.reach` (metres, default 3), `tool.name` (shown to the player).
- `materials[k].units` (default 1), see "Materials and loads".
- `field.origin` optional, `field.max_height` (metres a full cell is drawn
  at, default 0.6), `field.distribution`: `"noise"`, `"uniform"`, `"rings"`,
  `"patches"`.
- `depots[k].stock` optional for fill (defaults to infinite).
- `build.margin` (default 6).
- `parts[k].reach` (metres, collector only, from `radius` to 8) and the
  upgrade path `parts.<id>.reach`: how far the collector's nozzle goes.
- `look` optional: colours of ground, sky and fog for the scene; the view
  reads it, the rules never do.

## Tests

- Every test file imports `TESTKIT` and ends with the exit code TESTKIT gives,
  so `tests/run_all.jdb` can run each file as its own process and read red as
  a non-zero exit.
- A logic test never opens a window and never imports a view module.
- Images: absolute paths under `D:/usr/dev/cc-endlos/jdb/endlos/tests/out/`;
  accepted references in `tests/ref/`.

## EKSOUND (field owner, optional)

Sound is generated in code (mono 22050 Hz sample arrays per generator) and
played on the engine's 16 sampler tracks. Every call is a no-op when sound is
disabled or `OS.FEATURE("SOUND")` is false or no device opens.

```
EKSOUND.INIT(t AS MAP, enabled AS INTEGER)
EKSOUND.ACTIVE() AS INTEGER
EKSOUND.NEEDS_STATIONS(frame) AS INTEGER      TRUE on frames where FRAME wants EKFAB.STATIONS
EKSOUND.FRAME(frame, listener AS MAP, events AS ARRAY, stations AS ARRAY, players AS ARRAY, progress AS DOUBLE)
EKSOUND.CUE(name$)                             a one-shot outside the event list (rotate)
EKSOUND.SHUTDOWN()
EKSOUND.RENDER(name$, variant, seed) AS ARRAY  one generator, deterministic per seed (tests)
```

`EKFIELD.AMOUNT_AT(x, z) AS DOUBLE` gives the amount under a point (footstep surface).
`EKCMD.WOULD_DELIVER(p, depot$) AS INTEGER` is the loop's test before sending `deliver`.

## Input events and settings

EKINPUT owns `ON "KEYDOWN"` and `ON "MOUSEDOWN"` (a press and release inside one
frame still acts). No other module registers them; a module that needs them asks
EKINPUT. `EKINPUT.LOAD_SETTINGS(path$) AS STRING` reads the optional
`settings.json` beside main.jdb and answers "" or the first error. A pad enters as
`dev{"pad"}` through `TRANSLATE`, live through `READ_DEVICES`, in bots and replays
through `EKINPUT.PAD_FEED`. Escape is the `back_out` action: it closes the shop,
else drops a drag, else leaves build mode, else nothing. Quitting is not Escape.

`EKFIELD.TICK_RULE(dt)` runs once per world tick inside EKCMD.TICK, after
EKFAB.ADVANCE. `EKFIELD.DIRTY_RECTS()` and `AMOUNT_RECT(i0, j0, i1, j1)` are
read-only for EKVIEW; EKVIEW is the only caller of DIRTY_RECTS (it resets).
