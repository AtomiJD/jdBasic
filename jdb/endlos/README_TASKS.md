# Creating a new task

A task in endlos is one JSON file in `tasks/`. It holds the field, the
materials, the tool, the depots, the factory parts and the upgrades.
No module names a material or a task, so a new task needs no code.
`tests/test_task.jdb` checks this by scanning every module for the
material ids of all task files.

The authoring loop:

1. Write or change the file.
2. Run `tools/taskcheck.jdb` on it.
3. Read the error, or the report and its warnings.
4. Repeat until it says `OK`.

```
cd jdb/endlos
jdBasic tools/taskcheck.jdb tasks/my-task.json
```

| Exit code | Meaning |
| --- | --- |
| 0 | valid, no warnings |
| 1 | invalid: the error as `block.field: reason`, with line and column in the file |
| 2 | valid, with warnings |

The game loads a task with `EKTASK.LOAD(path$)`. The result is either
`{"ok": TRUE, "task": t}` with every default filled in, or
`{"ok": FALSE, "error": "..."}`. `taskcheck` uses the same call, so a file
it accepts is a file the game accepts.

## Units, loads and money

- **Field units.** The field holds `field.total` field units, spread over
  the cells by the distribution. It is stored in steps of 1/64 unit, and
  the sum is the total exactly.
- **Load units.** Taking from the field splits what is taken by the
  materials' `share`. A load (an inventory, a belt segment, a factory
  buffer) holds load units per material. One unit of a material stands for
  `units` field units, so the field units in a load are
  `SUM(load * units)`.
- **Capacity.** `tool.capacity` and part capacities count load units
  (`SUM(load)`).
- **Money.** A delivered unit of a material earns its `value`. Per field
  unit, a material is worth `value / units`.
- **Rate.** `tool.rate` and the part rates count field units per second.

## Key reference

Keys marked *required* must be present. Every other key gets the default
listed, and `LOAD` writes it into the task, so callers never test for a
missing key. An undeclared key is an error that names it, for example
`materials[0].colour: not declared`.

### Top level

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `id` | text, *required* | | the task's id |
| `title` | text, *required* | | shown to the player (German) |
| `description` | text | `""` | a sentence or two for the player (German) |
| `mode` | text, *required* | | `"clear"` or `"fill"`, see "The two modes" |
| `field` | map, *required* | | see below |
| `materials` | list, *required* | | at least one; see below |
| `tool` | map, *required* | | the hand tool every player starts with |
| `depots` | list, *required* | | at least one |
| `parts` | list | `[]` | the factory catalog |
| `upgrades` | list | `[]` | the shop |
| `prebuilt` | list | `[]` | parts that stand on the build grid at the start |
| `refund` | number | `0.5` | 0..1: the share of a part's price paid back when it is removed |
| `rule` | text | `""` | `""`, `"hidden"` or `"regrow"`, see "Rules" |
| `rule_params` | map | `{"rate": 0.05, "cap": -1}` | for `"regrow"`: `rate` 0 < rate <= 1 per second, `cap` >= 0 or -1 (no cap), see "Rules" |
| `goals` | map | `{"stars": [], "length": "medium"}` | `stars`: up to two thresholds in minutes, above 0 and ascending, see "Stars"; `length`: `"short"`, `"medium"` or `"long"`, the band taskcheck measures the hand finish against |
| `build` | map | `{"margin": 6}` | `margin` >= 0: metres of build area around the field |
| `economy` | map | `{"tier_bonus": 1.5, "start_money": 0}` | `tier_bonus` >= 1, see "Value progression"; `start_money` >= 0: the shared money at the start, booked as "start" (neither earned nor refunded) |
| `spawn` | list of `[x, z]` | see "Spawn" | start points of the players |
| `look` | map | `{"preset": "clear", "floor_kind": "tiles"}` | the scene: preset, floor kind, hills and colours, see "Look" |
| `sound` | map | see "Sound" | volume, music, ambience and tool families |

### field

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `cells` | `[nx, nz]`, *required* | | two whole numbers >= 2 |
| `cell_size` | number, *required* | | > 0, metres per cell |
| `total` | number, *required* | | a whole number > 0: field units in the whole field |
| `distribution` | text, *required* | | `"noise"` (dust drifts and ridges, dust along the walls), `"rings"` (concentric ridges around a point near the middle), `"patches"` (6 to 11 soft heaps), `"uniform"` (the same in every cell) |
| `seed` | whole number, *required* | | the same seed gives the same field |
| `origin` | `[x0, z0]` | the corner that centres the field on 0, 0 | lower corner of cell (0, 0) in metres |
| `max_height` | number | `0.6` | > 0: metres the fullest cell is drawn at |
| `finds` | whole number | `6` | 0..cells: how many finds the `"hidden"` rule hides |

Cell (i, j) covers x from `x0 + i * cell_size` and z from
`z0 + j * cell_size`.

The seed also draws a look layer, `EKFIELD.TINT()`: per cell 0..1, how far
the dirt leans from the materials' mixed colour towards the minor material
(1) or the main one (0), in broad soft blotches. It never changes during
play, and the rules, the digest and the saves do not read it.

### materials[k]

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `id` | text, *required* | | unique, not empty |
| `name` | text | the id | shown to the player |
| `value` | number | derived (see below) | >= 0: money per unit. Required unless a compactor makes this material |
| `color` | `[r, g, b]`, *required* | | three numbers 0..255 |
| `share` | number, *required* | | 0..1, and all shares sum to 1. The part of the field this material makes up; a compacted material has share 0 |
| `units` | number | `1` | > 0: field units one unit stands for. A compactor's output must have `ratio x` its input's units |
| `mass` | number | `ratio x` the input's mass for a compacted material, else absent | > 0: kilograms per unit, for the HUD and taskcheck |
| `tier` | whole number | written by `LOAD` | 0 for a raw material, +1 for each compaction |
| `derived` | true/false | written by `LOAD` | true when `value` was computed, not stated |

### tool

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `name` | text, *required* | | shown to the player; an upgrade may rename it |
| `radius` | number, *required* | | > 0, metres of the circle the tool works |
| `rate` | number, *required* | | >= 0, field units per second |
| `capacity` | number, *required* | | > 0, load units the player carries |
| `reach` | number | `3` | > 0, metres from the player to the aim point |

### depots[k]

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `id` | text, *required* | | unique |
| `name` | text | (none) | shown to the player |
| `position` | `[x, y, z]`, *required* | | centre of the zone; the zone must lie inside the build area |
| `size` | `[sx, sy, sz]`, *required* | | three numbers > 0: the zone a player walks into to deliver |
| `stock` | number | `-1` | fill mode: field units the depot can hand out, -1 for no limit |

### parts[k]

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `id` | text, *required* | | unique |
| `name` | text | the id | shown to the player |
| `kind` | text, *required* | | `"collector"`, `"belt"`, `"sorter"` or `"compactor"` |
| `price` | number, *required* | | >= 0 |
| `footprint` | `[w, d]`, *required* | | two whole numbers >= 1, build cells |
| `rate` | number | | > 0; required for every kind except `belt` |
| `radius` | number | | > 0; required for a `collector` |
| `reach` | number | `radius` | a `collector` only: at least its `radius`, at most 8 m; how far from the station its nozzle may go |
| `speed` | number | | > 0; required for a `belt` |
| `capacity` | number | | > 0 when given |
| `filter` | text | | required for a `sorter`: a material id |
| `input`, `output` | text | | required for a `compactor`: two different material ids |
| `ratio` | number | | required for a `compactor`: a whole number >= 2, input units per output unit |
| `bonus` | number | `economy.tier_bonus` | >= 1, this compactor's value factor |
| `unlock` | text | `""` | an upgrade id; the part can be built once that upgrade is owned, `""` from the start |

What each kind does in the factory (stations, ports, jams) is defined in
`CONTRACT.md`. In short: a collector works the field around itself like a
tool, a belt carries loads, a sorter sends its `filter` material out to
the side, and a compactor turns `ratio` units of `input` into one unit of
`output`.

A collector with a `reach` beyond its `radius` works at its nozzle, at the
station at first. When its circle yields nothing while it has room (clear
mode) or a load to place (fill mode), the nozzle moves to the cell within
`reach` of the station that is furthest from its target
(`EKFIELD.DIRTIEST`; of equal cells the nearest, then the first in cell
order, no randomness). With nothing in reach it looks again after a
second. The nozzle is saved with the station; `EKFAB.STATUS(id)` gives it
as `"nozzle"` `[x, z]`. A collector without `reach` stays at the station
and saves as before.

### upgrades[k]

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `id` | text, *required* | | unique |
| `name` | text | the id | shown in the shop |
| `price` | number, *required* | | >= 0 |
| `requires` | text | `""` | an upgrade that must be owned first; no cycles |
| `sets` | map | `{}` | path -> new value, applied when bought |

The paths `sets` accepts:

| Path | Value |
| --- | --- |
| `tool.name` | a text |
| `tool.radius`, `tool.capacity`, `tool.reach` | a number > 0 |
| `tool.rate` | a number >= 0 |
| `parts.<part id>.<price, radius, reach, rate, speed, capacity or bonus>` | a number >= 0; `reach` for a collector only, at most 8 m |
| `materials.<material id>.value` | a number >= 0 |
| `economy.tier_bonus` | a number >= 1 |

A `tool.*` path changes the tool of every player. After every purchase,
the values of the compacted materials are derived again.

### prebuilt[k]

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `part` | text, *required* | | a part id |
| `u`, `v` | whole numbers, *required* | | build cell, 0..nu-1 and 0..nv-1 |
| `rot` | whole number | `0` | 0..3 quarter turns |

The build grid has cells of 1 m and covers the field plus `build.margin`
on every side. `EKTASK.BUILD_GRID(t)` answers `[bx0, bz0, nu, nv]`:

- `bx0 = x0 - margin` and `bz0 = z0 - margin`
- `nu = CEIL(nx * cell_size + 2 * margin)`, and `nv` likewise along z
- cell (u, v) has its lower corner at (bx0 + u, bz0 + v)

`EKTASK.BUILD_AREA(t)` is the extent of that grid,
`[bx0, bz0, bx0 + nu, bz0 + nv]`. Depot zones and spawn points must lie
inside it.

## Value progression

A raw material states its `value`. A material made by a compactor may
leave `value` out, and then `LOAD` computes it from its input:

    value(output) = value(input) * ratio * bonus

`bonus` is the compactor's own `bonus`, else `economy.tier_bonus`. `LOAD`
writes the resolved `value`, the `tier` and `derived` into every material.

A stated value is allowed but must pay: `value(output) >= ratio *
value(input)`. Otherwise the error is
`materials[k].value: below ratio x input value`. A material that no
compactor makes and that has no value is
`materials[k].value: required (no compactor makes <id>)`.

Worked example: `tasks/check-a.json`, numbers from `taskcheck`.

| Material | units | tier | value | per field unit |
| --- | --- | --- | --- | --- |
| dust | 1 | 0 | 0.01 (stated) | 0.01 |
| bale (press: 100 dust) | 100 | 1 | 2.0 (stated, >= 100 x 0.01 = 1.0) | 0.02 |
| brick (stacker: 4 bales) | 400 | 2 | 2.0 x 4 x 1.5 = 12 (derived) | 0.03 |

The upgrade `up-market` sets `materials.bale.value` to 2.6 and
`economy.tier_bonus` to 1.8. After it, brick is worth
2.6 x 4 x 1.8 = 18.72, which is `taskcheck`'s "all upgr." column.
Compacting pays at every tier: dust sold raw brings 0.01 per field unit,
and as brick 0.03, or 0.0468 after `up-market`.

## The two modes

- **`"clear"`.** The field starts with the distribution and the goal is
  an empty field. The tool takes from the field into the player's load. A
  depot takes the whole load and pays every unit at its value.
- **`"fill"`.** The field starts empty and the goal is the distribution.
  A depot fills the load up to the capacity, in the proportions of the
  shares, drawing on its `stock` when it has one. The tool places the load
  into the field. At the next depot visit, the player is paid for exactly
  the units their tool placed since the last visit, at the same values as
  in clear mode.

The same `WORK` runs in both modes: it moves cells towards the target.
`PROGRESS` goes from 0 to 1, and the task ends at 1.

## Rules

| `rule` | Effect |
| --- | --- |
| `""` | nothing extra |
| `"hidden"` | `field.finds` cells hold a find, drawn from the seed. A find is revealed once its cell has come within 10 % of its start distance to the target. Nothing else changes. |
| `"regrow"` | Cleared ground slowly gathers dust again from neighbours that still hold some (clear), or a filled field settles: cells above their target pass to neighbours below theirs (fill). See "regrow" below. |

Any other value is refused, for example
`rule: unknown rule drought (known: hidden, regrow)`.

### regrow

Every 60 ticks (one second at 60 ticks per second) each pair of cells that
share an edge passes `rate * 1 s` (at most a quarter) of the difference
between them from the fuller to the emptier cell, in whole steps of 1/64
unit; nothing crosses the field edge. A cell that holds `cap` units or more
takes no more (`-1`: no cap). In a fill task a cell only passes what it
holds above its target, and only to a neighbour below its target, and never
more than either difference.

The field total is conserved, so nothing is earned or lost and the money
ceiling stays as it is. `PROGRESS` (the remaining distance to the target)
does not drop: in a clear task the dust only spreads, so cells that were
clean turn dirty again and have to be swept once more, which costs time.
The world calls `EKFIELD.TICK_RULE(dt)` once per tick; the step counter is
part of the snapshot, so a loaded world regrows on the same ticks.
`taskcheck` warns when one second of regrow fouls most of a swath that
the hand tool has just cleared.

## Stars

A finish earns 1 star, and 1 more for each threshold of `goals.stars` it
meets: a finish within `m` minutes meets the threshold `m`. With
`"stars": [20, 30]`, 18 minutes earn 3 stars, 25 minutes 2, 40 minutes 1.
Without thresholds (`[]`, the default) the end screen shows no rating.

- At most two thresholds, each above 0, the second above the first.
- taskcheck suggests thresholds from its pace. The second star is for a
  finish within 1.2 times the hand finish with tool upgrades. The third is
  for a finish within the tighter of 1.2 times the finish with the factory
  and 0.8 times the hand finish (only the latter without a factory).
  From 10 minutes on they are whole minutes, below that tenths.
- `tools/taskgen.jdb` writes the suggested thresholds into every task it
  makes.

## Spawn

`spawn` lists start points `[x, z]` in metres. `LOAD` always returns at
least 4 points, one per player slot:

- **Left out.** The first point lies 1 m beyond the first depot's zone, on
  the side that faces the field centre. The others stand beside it at
  offsets 0, +1.5, -1.5 and +3 m, along z when the depot faces the field
  along x, otherwise along x.
- **Fewer than 4 points given.** The missing points stand beside the
  first one at the same offsets.
- **More than 4 points given.** All of them are kept.

Every point, filled in or given, must lie inside the build area and
outside every depot zone. The errors are:

- `spawn[1]: outside the build area x -10..10, z -10..10`
- `spawn[0]: inside the zone of depot bin`
- `spawn[3] (filled): ...` for a point `LOAD` filled in

A default spawn can fail too: a depot in a corner of the build area pushes
the sideways points out of it. Give the points by hand then.

## Look

`look` sets up the scene. The rules never read it; the view does (see
`CONTRACT.md`). Four keys are checked:

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `preset` | text | `"clear"` | `"clear"`, `"golden"`, `"overcast"` or `"winter"`: light and weather of the scene |
| `floor_kind` | text | `"tiles"` | `"tiles"`, `"planks"` or `"carpet"`: what the floor is made of (`floor` stays its colour) |
| `setting` | text | `"outdoor"` | `"indoor"` or `"outdoor"`: a room (walls, roof beams, lamps, no sky) or the open air |
| `hills` | `[r, g, b]` | absent | three numbers 0..1: the colour of the hills; left out, the view takes it from the preset |

Every other key is a free colour for the view, for example
`{"preset": "golden", "floor_kind": "planks", "ground": [96, 92, 84], "sky": [186, 204, 222], "fog": [200, 205, 210]}`.
A wrong value is refused with its key, for example
`look.preset: not one of clear, golden, overcast, winter` or
`look.hills: must be [r, g, b], three numbers between 0 and 1`.

## Sound

Every sound is generated in code (`modules/eksound.jdb`); a task only tunes
it. The rules never read `sound`.

| Key | Type | Default | Range and meaning |
| --- | --- | --- | --- |
| `volume` | number | `0.8` | 0..1: the level of everything |
| `music` | true/false | `true` | a calm loop over C, Am, F, G; a second voice joins as the task progresses |
| `wind` | number | `0.2` | 0..1: wind in the background, 0 for none |
| `birds` | number | `0.2` | 0..1: how loud and how often birds call, 0 for none |
| `tools` | map | `{}` | tool name -> `"brush"`, `"broom"` or `"shovel"`: how the tool sounds at work; a tool not named here sounds like a broom |

The names in `tools` are the tool's `name` and the `tool.name` an upgrade
sets. From `showcase-snow`:

    "sound": {"wind": 0.5, "birds": 0,
              "tools": {"Handfeger": "brush", "Schneeschieber": "shovel", "Schneefräse": "shovel"}}

## What taskcheck reports

For a valid task, `taskcheck` prints:

1. The header: mode, field size, tool, depots, spawn.
2. Materials: share, units, tier, value, value per field unit, derived,
   and the value after all upgrades. With `mass` set, a line per
   material in kg per unit and the weight of the whole field.
3. Money: the field total sold as collected (tier 0) and fully compacted,
   each with the start values and after all upgrades.
4. Pace with the hand tool alone, for one player walking 3 m/s:
   - Work time is the larger of `total / rate` and one sweep,
     `covered area / (2 * radius * 3 m/s)`.
   - Trips are `total in load units / capacity`. Each trip walks to the
     nearest depot and back, less the tool's reach, from the average place
     of the work.
   - This is an estimate. On `check-mini` it says 24.7 s, and a bot that
     rakes rows 1 m apart takes 21.6 s.
5. Money at minute 0 (`economy.start_money`) and money per minute.
6. The solo time with tool upgrades. The same trips are played, but before
   the first trip (with the start money) and after every delivery the
   cheapest upgrade that changes the tool (any `tool.*` path), together
   with what it still requires, is bought as soon as the money covers it.
   The line names each purchase and its minute. On
   `check-a` this brings 1036 min with the toothbrush down to 136 min
   with the broom.
6a. The band: three numbers `tools/taskgen.jdb` tunes its tasks to, never
   warnings.
   - First purchase: the minute the simulation of item 6 buys its first
     upgrade (0 when no upgrade changes the tool).
   - Hand finish: the minutes of item 6, and of item 4 (alone).
   - Length: the band of the task's `goals.length` for the hand finish
     with tool upgrades (short 10-15, medium 20-30, long 45-70 min) and the
     band of the first purchase (1-3 min), each "in band", "below" or
     "above". A task outside its band is not a warning.
   - Factory payoff: the share of the field done when the cheapest
     collector, with every upgrade it still needs, is affordable in that
     simulation, plus the share whose tier-0 value equals its whole cost
     (the collector earning itself back). "none" without a collector.
   - Finish with factory: an estimate in minutes. From the moment the
     collector is affordable it works beside the hand at its `rate`, until
     it has taken what lies within its `radius` at its best spot.
   - goals.stars: the thresholds the task states, and the ones taskcheck
     suggests (see "Stars"); "none; suggested ..." when the key is absent.
7. The upgrade tree, indented. Each upgrade shows its price, the sum of
   its price and everything it requires, and the minute it becomes
   affordable with the hand tool, counting the start money ("from the start
   money" when that alone covers it). When that sum exceeds what the whole
   field brings sold as collected plus the start money, it says "not from
   raw sales alone".
8. For every part, the chain of upgrades that unlocks it.

Warnings, each printed with its numbers:

- **An upgrade nobody can buy.** Its price plus everything it requires
  exceeds what the whole field yields fully compacted after all upgrades,
  plus the start money.
- **A part that cannot pay for itself.**
  - Collector: placed at the best spot of the start field, its radius
    holds less value than its price.
  - Compactor: compacting all the field units of its input's chain gains
    less than its price.
- **A depot far from the work.** Half the work lies farther from every
  depot than half the field diagonal, and at least 10 m.
- **A capacity below one stroke.** One stroke is `rate / 60` field units
  in load units, checked for the tool as given and after all upgrades.
- **Fill mode, not enough stock.** Every depot has a stock, and together
  they hold less than `field.total`.

## Walkthrough: from check-mini to a new task

The outputs below are real runs.

**1. Copy and rename.**

```
cp tasks/check-mini.json tasks/my-task.json
```

Set `"id": "my-task"` and `"title": "Hof fegen"`, then run:

```
$ jdBasic tools/taskcheck.jdb tasks/my-task.json
Hof fegen  [my-task]
  mode clear, 8.00 x 8.00 m (16 x 16 cells of 0.5 m), patches, seed 3, rule none
  tool Rechen: radius 0.75 m, rate 360 units/s, capacity 300, reach 3 m
  depot compost-bin at [6, 0, 0], zone [2, 2, 2]
  spawn [[4,0],[4,1.5],[4,-1.5],[4,3]]

Materials (value per unit; per field unit = value / units)
  id          name              share  units tier     value  /field u  derived  all upgr.
  leaves      Laub               0.85      1    0    0.0500    0.0500  no          0.0500
  twigs       Zweige             0.15      1    0    0.0800    0.0800  no          0.0800

Money the field can yield (field total 2000 units)
  sold as collected (tier 0):         109.00   after all upgrades       109.00
  fully compacted:                    109.00   after all upgrades       109.00

Pace with the hand tool alone (one player, walking 3 m/s)
  taking by rate:           5.6 s   (total / rate)
  one sweep:               14.2 s   (64.0 m2 of work / (1.50 m swath x 3 m/s))
  trips:                      7     (2000.0 load units / capacity 300)
  walking:                 10.5 s   (each trip 4.5 m there and back; work lies 4.8 m from a depot, median)
  in all:                  24.7 s   (0.4 min, the sweep binds)
  money at minute 0:       0.00     (economy.start_money)
  money per minute:      264.75     (tier 0 values)
  with tool upgrades:      24.7 s   (0.4 min, 7 trips; bought as soon as affordable)
                      no upgrade changes the tool

Band (what tools/taskgen.jdb tunes a task to)
  first purchase:           0.0 min
  hand finish:              0.4 min with tool upgrades, 0.4 min alone
  length:                  short, hand finish 10-15 min: below; first purchase 1-3 min: below
  factory payoff:         110.5 % of the field (affordable at 60.0 %, then 55 earned back)
  finish with factory:      0.4 min (one collector beside the hand from when it is affordable)
  goals.stars:             [0.4,0.5] min (suggested [0.4,0.5])

Upgrades                                     price with req.   affordable with the hand tool
  up-blower (Laubsauger bauen)                  30        30   after 0.1 min

Parts and how they are unlocked
  collector (collector, 25)         up-blower  (upgrades 30)
  belt (belt, 1)                    from the start

OK, no warnings
```

Exit code 0: the copy is a valid task without warnings.

**2. A mistake.** Write `"colour"` instead of `"color"` in the second
material:

```
$ jdBasic tools/taskcheck.jdb tasks/my-task.json
INVALID tasks/my-task.json
  materials[1].color: required
  at line 8, column 5
```

Exit code 1. The required key is reported first, at the start of the
object that lacks it. Put `"color"` back.

**3. A compactor chain.** Add a material without a value, a compactor
that makes it, and an upgrade that unlocks the compactor:

```json
{"id": "leaf-bag", "name": "Laubsack", "color": [90, 110, 60], "share": 0, "units": 20}
```

```json
{"id": "bagger", "name": "Laubpresse", "kind": "compactor", "price": 25, "footprint": [2, 2],
 "input": "leaves", "output": "leaf-bag", "ratio": 20, "rate": 10, "unlock": "up-bagger"}
```

```json
{"id": "up-bagger", "name": "Laubpresse bauen", "price": 200, "requires": "up-blower"}
```

`units` is 20 because one bag holds 20 leaves (`ratio` x 1). The report
shows the derived value, 0.05 x 20 x 1.5 = 1.5, the higher money
ceiling, and the new branch of the tree, with one warning (excerpt):

```
  leaf-bag    Laubsack           0.00     20    1    1.5000    0.0750  yes         1.5000
...
Money the field can yield (field total 2000 units)
  sold as collected (tier 0):         109.00   after all upgrades       109.00
  fully compacted:                    151.50   after all upgrades       151.50
...
Upgrades                                     price with req.   affordable with the hand tool
  up-blower (Laubsauger bauen)                  30        30   after 0.1 min
    up-bagger (Laubpresse bauen)               200       230   not from raw sales alone (109)

Parts and how they are unlocked
  collector (collector, 25)         up-blower  (upgrades 30)
  belt (belt, 1)                    from the start
  bagger (compactor, 25)            up-blower -> up-bagger  (upgrades 230)

WARNINGS (1)
  - upgrades[1] up-bagger: costs 230 with what it requires, the field yields at most 152 (fully compacted, after all upgrades)
```

Exit code 2. The whole field earns at most 151.50 even when every leaf is
bagged, so an upgrade costing 230 with its requirement can never be
bought.

**4. Fix the warning.** Lower `up-bagger` to 40 and run again. The report
ends with:

```
Upgrades                                     price with req.   affordable with the hand tool
  up-blower (Laubsauger bauen)                  30        30   after 0.1 min
    up-bagger (Laubpresse bauen)                40        70   after 0.3 min

Parts and how they are unlocked
  collector (collector, 25)         up-blower  (upgrades 30)
  belt (belt, 1)                    from the start
  bagger (compactor, 25)            up-blower -> up-bagger  (upgrades 70)

OK, no warnings
```

Exit code 0. The task is finished: the game loads it with
`EKTASK.LOAD("tasks/my-task.json")`.

To keep it as a tested task:

- load it in `tests/test_task.jdb`;
- add it to the list in the suite "no module names a material";
- `tests/test_taskcheck.jdb` checks every file in `tasks/` and expects
  exit 0 from each.

`tasks/showcase-snow.json` is a complete example:

- clearing snow on a 40 x 40 m yard
- powder snow -> snowball -> ice block over three tiers
- two depots
- the tool family Handfeger, Schneeschieber, Schneefräse
- the `hidden` rule
- `spawn` left to the default

## Generator

`tools/taskgen.jdb` writes a complete task from a seed:

```
$ jdBasic tools/taskgen.jdb 17               (theme picked by the seed)
$ jdBasic tools/taskgen.jdb 17 snow          (theme named)
$ jdBasic tools/taskgen.jdb 17 snow tasks/gen/gen-snow-17.json
$ jdBasic tools/taskgen.jdb 17 snow - length=long rule=hidden parts=sorter id=my-task
```

Options after the output path (`-` keeps the default path) fix what the
seed would draw:

| Option | Values |
| --- | --- |
| `length=` | `short`, `medium`, `long` |
| `mode=` | a mode of the theme |
| `rule=` | a rule of the theme, `none` for no rule |
| `parts=` | `factory` (collector and belt), `sorter` (and the sorter), `full` (and both compactors, their products and the market upgrade; the default) |
| `id=` | the task's id (and the default file name) |
| `live=` | `on` (the default): tune against the bot as well; `off`: the formula alone |
| `gain=` | `off` (the default); `on`: also play the task to the end by hand and with the factory, and tune until the factory saves its share of the time (see below). A task tuned that way can differ from the one `gain=off` writes |
| `gain_rounds=` | with `gain=on`: how many factory runs a seed gets, a whole number from 1 (default 8) |
| `gain_min=` | with `gain=on`: the minutes a hand run may take (default 1.3 times the upper end of the length band) |

An option the theme does not offer is refused by name, for example
`ERROR seed 5 theme yard: mode=fill: theme yard has clear`.

The output defaults to `tests/out/gen/gen-<theme>-<seed>.json`, and the
id is `gen-<theme>-<seed>`. The same seed and theme always give the same
bytes, on both backends. Naming the theme the seed would pick gives the
same file too.

**Themes are data.** Each file in `tools/themes/*.json` holds:

- `modes`, and for each mode whole German titles and descriptions;
- the distributions, look presets, floors (`floors`) and rules that fit, and
  its `setting`;
- the raw materials: `main` ones, each with its two products (`tier1`,
  `tier2`), and `minor` ones, every colour as a `[low, high]` range, each
  raw material with its `mass`;
- three levels of tools, each with its sound family;
- names for depots, the five parts and the market upgrade;
- ranges for ground, sky and fog, wind and birds, and `max_height`.

The generator holds no theme name, material, tool or depot; a test checks
that. A theme with a missing key, without a main and a minor material, or
with broken JSON is refused by name, for example
`ERROR theme no_minor: raw needs at least one main and one minor material`.
To add a theme, copy a file in `tools/themes/` and change its words and
colours; nothing else changes.

**How a task reads in the view.** A theme the view would show poorly is
refused by name. A drawn task that reads poorly ends its attempt and the
choices are drawn again, like a task outside the band:

| Rule | Check |
| --- | --- |
| contrast | the dirt (the main and the minor colour mixed by share) differs from its floor by at least 0.25 in relative luminance. A theme pair needs one floor it stands out on; a task gets one of those floors |
| no lawn | no material or product where green leads red and blue by 10 or more |
| spread | a main and a minor material at least 50 apart in RGB |
| distribution | no `"uniform"` (one flat colour) |
| fill | a fill task is never lit `"golden"`: the accent hides the target outline and ghost |
| floor saturation | every floor, and so the floor a cleaned cell reveals, at most 0.35 saturated (HSL), the view's default colours included; the default carpet [132, 58, 62] (0.39) reads as a red stripe |
| no snow | outside a winter look, no light colour (luminance above 0.45) where blue leads red by 8 or more |

A theme's `floors` lists the floor kinds that fit, each with an optional
`color` range (written to `look.floor`; without it the view's colour of the
kind counts). `setting` is `"indoor"` or `"outdoor"` and goes to
`look.setting`. An optional `main_share` `[low, high]` (within 0.5..0.95,
default 0.75..0.9) sets how much of the field the main material makes up;
a lower share mixes more of the minor material in. Each raw material
carries a `mass` in kg per unit.

`jdBasic tools/taskgen.jdb look <task.json|theme>` runs only these checks
and prints `LOOK <name>: reads well` (exit 0) or the fault (exit 1). It
works on hand-written tasks too, for example
`LOOK tests/taskgen/task_golden_fill.json: look.preset: golden hides the target of a fill task`.

**What a task gets.**

- One main and one minor material, and the main material's two products.
- A length, short, medium or long, written to `goals.length`, and a field
  that grows with it: 40 to 56 cells of 0.25 m a side for short, 56 to 80
  for medium, 80 to 112 for long.
- Three tools: one in hand, sized to the field, and two upgrades.
- One or two depots beside the field.
- A factory of collector, belt, sorter and two compactors. One upgrade
  unlocks the chain of collector, belt, sorter and first compactor; the
  second compactor and the market upgrade follow it (less with `parts=`).
- The look and the sound of its theme, with `look.setting` from the theme.
- A rule: `"regrow"` only in clear mode.
- Star thresholds from its pace.

**Tuning.** Every random choice is drawn first, in a fixed order. Then the
task is written, loaded back with `EKTASK.LOAD` and measured twice: by the
formula (`TASKPACE.REPORT`, what `taskcheck` prints) and live, by the bot
playing it through the input (`EKPACE.RUN` with `EKBOT`).

The starting tool is sized to the field: its rate is the field total times
5 % over 3 minutes, divided by 0.75, the share of the rate the bot turns
into progress (0.70 to 0.91 measured). So a long task starts as fast in
per cent as a short one. The rate is what counts: on gen-garage-11, a wider
radius alone gained nothing (0.62 % to 0.63 % in 3 min) and a doubled rate
doubled the progress. Length then comes from the tool upgrades. A short
task gets the gains it draws, a long one a small part of them, and the
tuning moves that share until the formula's hand finish lies in the band.

| Target | Measured by | Band |
| --- | --- | --- |
| by hand with the starting tool, first 3 min | bot, sweep plan | at least 4.2 % of the field |
| first tool upgrade affordable | bot, sweep plan | 55 to 95 s |
| first machine (collector and belt) building | bot, factory plan, chain of the collector | 3 to 4.5 min |
| hand finish with tool upgrades | formula | the band of the length: short 10 to 15, medium 20 to 30, long 45 to 70 min |
| factory payoff | formula | below 50 % of the field |
| factory gain (`gain=on`) | bot: finish by hand with the tool upgrades against the factory plan, then the finish plan | the factory saves at least 15 % of the hand time on short, 20 % on medium, 25 % on long |

A live miss moves the starting rate, the first upgrade's price or the
price of the collector and its unlock, and the round runs again. With
`live=off` only the formula counts, and the first purchase must lie in
1 to 3 min. The bot finishes a task slower than the formula says:
gen-yard-13, 12.8 min by the formula, was finished by the bot by hand (the
finish plan buying only the tool upgrades) at 14.2 min.

**The factory is the faster way to finish.** One upgrade unlocks collector,
belt, sorter and first compactor; those parts cost a quarter of what they
used to (`CHAIN_PRICE`). The collector's nozzle reaches 6 m, at most half the
field side (`NOZZLE_REACH`), so it does not stall once its own circle is
clean. The belt runs at least 1.5 (`BELT_SPEED`) and carries what the
collector takes. On short tasks the factory rates start at 1.25 times the
plain ones (`FAB_START`). Measured with the bot, factory plan then finish
plan, against the hand finish:

| Task | Length | By hand | Factory, then finish | Saved |
| --- | --- | --- | --- | --- |
| gen-yard-13 | short | 14.17 min | 11.70 min | 17.4 % |
| camp-06 | medium | 25.08 min | 15.52 min | 38.1 % |
| camp-09 | long | 50.59 min | 32.43 min | 35.9 % |

Before this rework the factory made the finish slower or barely faster:
gen-yard-13 18.57 min, camp-06 26.81 min, camp-09 48.62 min.

**`gain=on` ends.** A round that misses the gain raises the factory rates
by a quarter and plays the factory again. Where that raise brought the
factory at most 2 % more field units than the round before, the collector's
`reach` goes to its limit instead (8 m, at most half the field side) and
the rates go back to those of the round before. Two bounds end that, each with
an `ERROR seed <n> theme <t>: gain=on: ...` line and exit 1:

| Bound | Refusal |
| --- | --- |
| the hand run: 1.3 times the upper end of the length band (`HAND_LIMIT`, or `gain_min=`) | `the bot does not finish <id> by hand within <m> min (progress <p> %, <plan and the bot's note>)` |
| 8 factory runs for a seed (`GAIN_ROUNDS`, or `gain_rounds=`) | `factory gain <g> % under the aim <a> % at factory rates x<f> and nozzle reach <r> m (hand <m> min, factory then finish <m> min) after 8 gain rounds; the factory took <u> of <total> field units, <u> in the round before` |

`gain=on` also works with `live=off`: the formula tunes, the bot plays only
the gain. A factory run plays no longer than the hand took.

A factory that higher rates do not help has emptied what its nozzle
reaches. On gen-beach-56 (long, 28 m a side) the factory took 28 to 29 % of
the field at rates x1, x4 and x16 with reach 6 m, and the gain stayed at 18
to 22 % against an aim of 25 %; with reach 8 m at rates x1 it is 27.3 %.
The `GAIN` line ends with the reach the task was written with.

The hand finish the tuning aims at is drawn inside the band, so the tasks
of one length do not all take the same time. The bands live in
`tools/taskpace.jdb` (`TASKPACE.LENGTH_BAND`), which taskcheck reads too.

After 14 rounds without success the choices are drawn again (an attempt).
After 6 attempts the generator exits 1 and names the seed. The last two
lines read
`PACE <id> hand 1 min <p> %, 3 min <p> %, 10 min <p> %; first upgrade affordable at <s> s; first machine building at frame <f> (<m> min)`
(the bot with the starting tool for 10 minutes, and the live check) and
`GEN <id> attempts <a> rounds <r> first <m> hand <m> factory <pct> stars <[m1,m2]> length <name>`.
A task in the band gets the `goals.stars` taskcheck suggests (see "Stars").
A live run costs about 80 s per task. So `tests/test_taskgen.jdb` and
`tests/test_campaign.jdb` regenerate one task live each (a showcase and a
campaign entry) and the rest by the formula; with `live` as the argument
they make every theme, showcase and generated entry live (about 25 and
15 min).

**Checking many seeds.** `tools/gensweep.jdb <count> [first_seed] [csv] [option ...]`
runs the generator and `taskcheck` on each seed, with the options passed on
to every taskgen run. It writes one CSV row per seed and prints how the band
numbers and the money are spread, over all seeds and for each length. With
the live pace it adds the measured pace by length and by theme. Every tool
creates the folder it writes into.

**Looking at a field.** `tools/genpreview.jdb <task.json> <out.png>`
draws the field from above. Each cell runs from near black to a light tint
of the main material's colour by its share of the fullest cell, so snow on
white ground still shows its shape. It prints `SPREAD <cv> <empty>`: the standard
deviation of the cells over their mean, and the share of nearly empty
cells. A uniform field has a spread near 0, and the themes do not offer
`"uniform"`.
With `colours` after the output path it draws the colours the view starts
from instead: the dirt (the raw materials mixed by share) over the floor
colour by each cell's share, and a band across the middle swept clean to
show the floor a cleaned cell reveals.

The tasks in `tasks/gen/` are generated showcases, one per theme, two of
each length, drawn without options. Each regenerates byte for byte from the seed and theme in its
name.

## Campaign

`tasks/campaign.json` puts tasks in the order a player meets them:

```
{
  "id": "endlos", "title": "Endlos: vom Gartenweg zur Fabrik",
  "mechanics": ["sorter", "compactor", "fill", "regrow", "hidden"],
  "entries": [
    {"id": "check-mini", "file": "tasks/check-mini.json", "unlock": {"stars": 0}},
    {"id": "camp-02", "file": "tasks/campaign/camp-02.json", "unlock": {"stars": 1},
     "gen": {"seed": 3, "theme": "attic", "length": "short", "rule": "none", "parts": "factory"}},
    ...
```

- An entry opens when the stars of the whole campaign reach its
  `unlock.stars`. Each task counts once, with its best finish.
  `EKCAMPAIGN.UNLOCKED(c, stars)` gives the open entries.
- `gen` is the recipe of a generated task: `tools/taskgen.jdb <seed>
  <theme> <file> length=... rule=... parts=... gain=... id=<id>` writes it
  again, byte for byte. Its tasks lie in `tasks/campaign/`. camp-03
  carries `"gain": "on"`: with the default factory rates its factory saved
  11 % of the hand time, under the 15 % of a short task.
- `mechanics` is the order the campaign brings its mechanics in. A task
  has the sorter or the compactor when they are among its parts, fill
  when it is a fill task, regrow or hidden by its rule
  (`EKCAMPAIGN.MECHANICS`).

`tools/campaign.jdb [file]` checks a campaign the way taskcheck checks a
task. It prints a table of the entries, with each first mechanic in
capitals. It ends with "OK" (exit 0) or lists every error (exit 1):

- every task loads, has the entry's id, makes taskcheck warn about nothing
  and states `goals.stars`;
- difficulty rises: the hand finish with tool upgrades never falls by more
  than 2 % from one entry to the next (generated tasks of one length are
  tuned to nearly the same finish);
- every mechanic is introduced before it is required: an entry brings at
  most one mechanic that no earlier entry had, new mechanics come in the
  order of `mechanics`, and each of them comes at some point;
- every unlock can be reached: at most two stars for each earlier entry,
  and no more than the earlier entries can give together (1 star plus 1 for
  each threshold).

The campaign has 12 entries:

| # | Task | Length | Cells | Hand (min) | Unlock | New |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | check-mini | short | 16 | 0.4 | 0 | collector and belt |
| 2 | camp-02 | short | 56 | 12.9 | 1 | |
| 3 | camp-03 | short | 56 | 12.8 | 3 | sorter |
| 4 | camp-04 | short | 48 | 14.0 | 4 | compactor |
| 5 | check-b | medium | 64 | 17.4 | 6 | fill |
| 6 | camp-06 | medium | 64 | 23.1 | 7 | regrow |
| 7 | camp-07 | medium | 64 | 23.5 | 9 | |
| 8 | camp-08 | long | 80 | 47.8 | 10 | |
| 9 | camp-09 | long | 96 | 47.5 | 12 | hidden |
| 10 | camp-10 | long | 112 | 47.7 | 13 | |
| 11 | showcase-snow | long | 160 | 78.6 | 15 | |
| 12 | check-a | long | 128 | 136.2 | 16 | |

## Errors you will meet

Every error reads `block.field: reason`. Some examples, all from
`tests/bad/`:

| Error | Cause |
| --- | --- |
| `materials: shares must sum to 1, got 0.95` | shares do not add up |
| `materials[1].share: must be between 0 and 1` | a share out of range |
| `materials[1].mass: must be > 0 (kg per unit)` | a mass of 0 or below |
| `parts[0].ratio: units of bale (40) must be ratio x units of leaves (50 x 1)` | output units do not match the ratio |
| `materials[0].id: compactor cycle leaves -> bale -> leaves` | a compactor chain that loops |
| `upgrades[0].requires: cycle up-a -> up-b -> up-a` | requirements that loop |
| `upgrades[0].sets: unknown path tool.raduis` | a misspelt path in `sets` |
| `depots[0].position: zone lies outside the build area x -10..10, z -10..10` | a depot off the build grid |
| `economy.start_money: must be >= 0` | a negative start money |
| `sound.tools.Rechen: must be one of brush, broom, shovel` | an unknown tool family |
| `sound.tools.Besen: no tool has this name` | a family for a tool the task does not have |
| `goals.stars[1]: must be above goals.stars[0] (20), the thresholds ascend; got 10` | thresholds out of order |
| `json: the text does not parse whole (a missing comma or a repeated key)` | `taskcheck` adds the place, for example `line 7, column 3: a comma is missing before this` |
