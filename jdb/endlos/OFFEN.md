# Open points and measurements

## Questions for the owner

- Fill mode payout: decided 2026-12-11, pay at the next depot visit for units placed since the last one. Values follow the progression in CONTRACT.md "Value progression" (compacted worth more, generic via data).
- Fill mode payout for machines: a spreader is paid at once in the factory tick for what it placed (machines never visit a depot). Decided by the lead; change it if the depot rule should hold for machines too.

## Contract changes

- `EKFAB.STEP` is `EKFAB.ADVANCE`: STEP is a keyword and cannot name a function.
- `EKECON.REFUND(amount)` books refunds apart from spending.
- `EKBUILD.REFRESH()` after a bought upgrade; `EKBUILD.BUILD_FREE` for prebuilt parts.
- `EKBUILD.CHECK` refuses in the order unknown, outside, depot, occupied, locked, money.
- `EKFIELD.WORK(..., carrier$)`: fill payouts are counted per carrier.
- Task key `spawn` (start points per player), `EKTASK.BUILD_GRID`, `EKFIELD.DIGEST`.
- A command for frame f first ticks the frames before it, so live play and replay run in the same order.
- `ekhud.jdb` moved from the view owner to the factory owner for the HUD redesign.
- Collector part key `reach`, `EKFIELD.DIRTIEST`, `"nozzle"` in `EKFAB.STATUS` (field round 10; the field owner wrote in `ekfab.jdb` with approval).
- Generated tasks: `up-collector` unlocks collector, belt, sorter and first compactor; `up-sorter` and `up-press` are gone from `tools/taskgen.jdb`. Hand-written tasks keep their own upgrade names.
- New view exports: `EKVIEW.DEPOT_MODELS`, `EKVIEW.HOSE_NOZZLE`, `EKMODEL.AUTHORED_DEPOTS`, `EKMODEL.DEPOT_KIND$`, `EKMODEL.DEPOT_TITLE$`, `EKWALK.SCRUB_REACH`. `EK_DEPOT=code` keeps the code gantry.
- `EKLOOP` keeps a refused tool use as use flag 2: only `EKWALK.ANIMATE` plays its stroke, every other reader still tests for 1.
- `EKTASK.REACH_LIMIT()`: the most a collector's `reach` may be (the lead wrote in `ektask.jdb`). `tools/taskgen.jdb` options `gain_rounds=` and `gain_min=`; its `GAIN` line ends with the nozzle reach.
- A waiting collector runs its nozzle's look timer, and `EKFAB.TUNE` drops its stall: an upgrade bought while it waits works from the next tick (rules round 17; the lead took the rules owner's change into `ekfab.jdb`). A save written before that is refused more often on load; `SAVE_VERSION` was not raised.

## Measurements (installed Build 133, interpreter)

| What | Cost |
| --- | --- |
| EKFIELD.WORK, 128 x 128, radius 0.6 | 0.12 to 0.25 ms |
| EKFIELD.PROGRESS, cached | about 1 us |
| EKFIELD.HEIGHTS | about 1 ms |
| EKFIELD.SNAPSHOT as JSON / DIGEST | 16 ms / 1.8 ms |
| EKFAB.ADVANCE, 200 belt segments + 10 machines | 2.3 ms mean, 3.4 ms worst |
| EKFAB.GOODS, 375 items | 1.2 ms |
| APPLY use_tool + TICK, 128 x 128 | 0.4 ms per frame |
| WORLD_HASH, 128 x 128 | about 2 ms: once a second at most, never every frame |
| EKSAVE, 50k frames with checkpoints every 600 | WRITE 33 ms / 185 KB, READ 65 ms |
| TAPE.FRAME + EKINPUT.POLL | 0.08 ms |
| View (round 1, doubles) | 22 to 25 draw calls, cpu_ms median 3.4, script 14 ms per frame of which view 5.2 ms |

## -c attempts

- EKTASK, EKFIELD, EKECON: each compiles; native output equals the interpreter (field round 1 and 2).
- EKFAB, EKBUILD: compile; native output byte-identical on a clear-mode chain. Fill mode, round robin and L lines not yet run native.
- All seven state modules plus EKHEAD and EKBOT compile; check-mini finish and save/load are hash-equal on both backends, the save file byte-identical (tests/c_campaign/REPORT.md). #1644 is worked around in EKFIELD.

## Gaps in the language or runtime (filed)

- #1640 FOR variable in a FUNC writes the importer's global of the same name. Rule here: DIM every loop variable locally.
- #1641 -c: nested assignment on a FUNC-returned map holding a JSON.PARSE map.
- #1642 JSON.PARSE accepts malformed JSON silently. EKTASK and EKSAVE guard against it.
- #1643 SCHEMA treats a field map with key "kind" as a built schema.
- #1644 -c: string array from JSON.PARSE plus "" stringifies as one string.
- #1645 native: BOOLEAN into an AS INTEGER global converts on one backend only.
- #1646 -c: SUM(x, axis) refused unless a SCHEMA-importing module comes first.
- #1647 native SLICE costs a whole copy.
- #1648 TAPE: record and replay gamepad state.
- A key press and release within one frame: solved in EKINPUT through ON "KEYDOWN" / "MOUSEDOWN" (TAPE calls them per event). Untested in a real window.
- TAPE cannot carry gamepad state, so a recording with a pad does not replay (jdBasic ticket).
- regrow conserves the field total, so clear-mode progress cannot drop under it; cleared cells get dirty again instead. Counting progress by clean cells is the option if that is wanted.
- `tools/taskgen.jdb` with `gain=on` raises the collector's `reach` to its limit where higher factory rates bring no more field units (#1670). Seed 56 generates that way (gen-beach-56, gain 27.3 % at rates x1, reach 8 m; 2703 s with five other generations beside it). Seed 22 now generates at x1.953 with reach 8 m (gain 32.2 %) instead of x4.768 with reach 6 m; camp-03 and seeds 4, 9, 29 are byte for byte as before. The 60-seed sweep was not rerun, and neither the reach step nor the round cap is in the suite: both need a task played to the end more than once.
- `tests/bot_walk.jdb` with the authored worker sits on its limit "script time within 1.32 of the reference": 1.312, 1.316 and 1.324 in three runs alone on 2026-12-13, red once in a full `run_all long`. The code worker passes. The limit is the view owner's.
