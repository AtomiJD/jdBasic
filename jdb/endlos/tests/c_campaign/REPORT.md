# -c campaign over the state layer

Runtime `D:/usr/bin/jdbasic/current/jdBasic.exe`; every program runs from
`jdb/endlos` and starts no process.

- `finish.jdb`: the seven state modules plus EKHEAD and EKBOT; check-mini to
  100 % with EKBOT "finish", WORLD_HASH every 300 frames and at the end.
- `saveload.jdb`: the same play, EKSAVE.WRITE at 50 % (frame 903), a fresh
  world, EKSAVE.READ, EKHEAD/EKBOT restored from a side file, played to 100 %.
- `field_rt.jdb`: EKFIELD SNAPSHOT -> JSON -> RESTORE -> SNAPSHOT, key by key.
- `regrow.jdb`: the regrow rule, clear and fill, DIGEST every 300 ticks.
- `dirty.jdb`: DIRTY_RECTS after INIT, 20 windows (the 16 cap), a bridge.
- `each/only_<MODULE>.jdb`: one IMPORT each, to see every module compile alone.

| module | compiles | runs | hash equal | notes |
| --- | --- | --- | --- | --- |
| EKTASK | yes | yes | yes | |
| EKFIELD | yes | yes | yes | native READ failed before the fix: SNAPSHOT copied `depot_ids + ""`; after a RESTORE (JSON-parsed array) native `+ ""` gives the string `"[compost-bin]"`, so "snapshot field does not restore to itself". Now copied through JSON like `finds`. Repro `repro/plus_empty.jdb`. regrow and DIRTY_RECTS identical on both backends |
| EKECON | yes | yes | yes | |
| EKFAB | alone: no; in the programs: yes | yes | yes | `-c` rejects `SUM(sg, 0)` (ekfab.jdb:248) as "SUM takes one array" unless a library IMPORT came first (EKTASK imports SCHEMA). jdBasic false positive, import-order dependent. Repro `repro/sum_axis.jdb` (fails) vs `repro/sum_axis_schema.jdb` (compiles, prints [4, 6]). "finish" builds no part, so placed machines are covered by test_fab, not here |
| EKBUILD | yes | yes | yes | no part placed in "finish" |
| EKCMD | yes | yes | yes | |
| EKSAVE | yes | yes | yes | native READ works after the EKFIELD fix; the save file is byte-identical on both backends |
| EKHEAD (tests) | yes | yes | yes | its side snapshot differs in form: `"left": true` natively, `1` interpreted (held_left/held_right AS INTEGER fed a map boolean, ekhead.jdb:168-173). World hash unaffected. jdBasic: a BOOLEAN stored into an AS INTEGER variable converts on one backend and not the other, in both directions: `repro/bool_int2.jdb` (interp 1, native true), `repro/bool_int3.jdb` (interp true, native 1) |
| EKBOT (tests) | yes, 1 warning | yes | yes | warning at ekbot.jdb:744 `Spine([chain[0]], ...)`: "mixed-element array literal, parameter CHAIN not AS DYNAMIC". ekbot.jdb:540 `opts{"chain"} + ""` is the EKFIELD pattern and turns a passed chain into a string natively. Neither is reached by "finish" |

Results:

- finish: interpreter and native output identical, 1858 frames, money 68.1,
  end hash `35c416a0...faecf15`.
- saveload: interpreter and native output identical; the hash after the load
  equals the hash at the save, and the end hash equals the straight run.
- test_field, test_task, test_econ compiled with `-c`: all green natively.

Native cost found on the way: `SLICE(a, 0, 10, 12)` on a 128 x 128 matrix
takes 0.021 ms natively against 0.0008 ms interpreted, close to a copy of the
whole matrix; so AMOUNT_RECT 12 x 12 (0.023 ms) is no cheaper than AMOUNT()
(0.027 ms) natively, while interpreted it is 40 times cheaper (0.014 against
0.555 ms). Repro `repro/slice_cost.jdb`.
