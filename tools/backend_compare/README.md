# backend_compare

Generates jdBasic programs, runs each one interpreted and compiled with `-c`,
and reports the expressions the two backends answer differently.

```
build/jdBasic.exe tools/backend_compare/compare.jdb <seed> <size> [options]
```

Run it from the repository root. `seed` fixes the programs: the same seed and
size give the same cases with the same values. `size` is the number of
expressions over all families, `0` for every case of the tables.

| option | meaning |
|---|---|
| `--jdb path` | the jdBasic under test (default `build_test/jdBasic.exe`, then `build/jdBasic.exe`) |
| `--out dir` | programs, logs and result (default `tmp/backend_compare/s<seed>_n<size>`) |
| `--families a,b` | of `ops`, `builtins`, `positions` |
| `--modes a,b` | of `off`, `rc`, `poison`: `rc` compiles with `JDB_TEXT_RC=1`, `poison` runs those programs under `JDB_RC_POISON=1` too |
| `--chunk n` | expressions per generated program (default 200) |
| `--timeout s` | seconds a program may run (default 60) |
| `--compile-timeout s` | seconds a compile may take (default 10) |
| `--names a,b` | of the chosen cases, those of these operators, builtins or positions; with size 0 every case of them |
| `--only id,id` | just these cases, by the ids of a result |

## What it writes

- `result.md`: totals per mode, the outcomes that change between modes, and
  one section per group (family, kind of divergence, where it is filed,
  operation class or position) with its count, its smallest case as source,
  what each backend printed, and whether the case still diverges as a program
  of its own.
- `findings.tsv`: every divergence, one line each.
- `prog/`: the generated programs, the compiler logs and what each run printed.

## How a case runs

Every case is one `SUB` that declares its own values and prints
`id|value|~`, or `id|ERR|message` when the expression raises. Two outcomes
agree when both print the same value or both raise; numbers with a fraction
are compared to five significant digits and error messages are not compared.
A program the compiler refuses, does not finish, or that dies before its end
marker is cut down until the cases that cause it stand alone.

## Tables

| file | holds |
|---|---|
| `forms.json` | kinds of values, their literals, and the carriers that hold them |
| `ops.json` | operators and the kinds each is documented for |
| `builtins.json` | builtins and the kinds each is documented for |
| `positions.json` | positions a value can sit in, and the probes applied to it there |
| `known.json` | which ticket, or `documented`, a divergence is filed under |

A row added to a table adds its cases; the ids of the cases after it in the
same family move, so a result names the seed and size it came from.
`bcforms.jdb`, `bcops.jdb`, `bcbuiltins.jdb` and `bcpos.jdb` turn the tables
into cases, `compare.jdb` runs and compares them.
