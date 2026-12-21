# Cells carry their kind: what is left to decide

Trakr #1390. Belongs to epic #1261 (`doc/design/variant_native_plan.md`).
Its decisions 5 ("VARIANT compiled as the VM Value") and 7 ("one container
model") already say that every value carries its kind; this note does not
reopen them. It is the inventory those two stages need, with what is
measured and what is not, and the choices still open inside them.

State: main at 42162e75, 2026-12-04.

**Decided 2026-12-04:** the five proposals of the table at the end, as
written. Prototype VM cells for arrays and maps behind a switch, then go
or stop; order #1298-#1300 and the USE capture leak, prototype, stage 7,
stage 6; guessing fixes stay parked; `-c` refuses NONE into a `$`
variable without a conversion, after a sweep; TYPE instances get a tag of
their own now.

## The rule

A compiled program never decides what a value is from its bits, a range,
an address or a table of live objects. The kind travels with the value
from where it is made, or `-c` refuses the program.

## Where compiled code guesses

Read-only survey of `src/llvm_codegen.cpp`, `src/jdb_runtime.cpp` and
`src/vm_bridge.cpp`.

| Guess | Sites | Cause |
|---|---|---|
| Bit range `4096 <= bits < 2^47` taken as a pointer | `bits_look_ptr`, `bits_may_be_ptr`, `bits_look_like_ptr` and about 20 inline tests (runtime 6 callers + 11 inline, bridge 2, codegen 5 helpers) | a container carried under the static tag F64 |
| Cell found by equal bits | `jdb_array_classify_elem` (6 callers), `__hof_arg_tag` | per-cell tags missing or lost |
| Table of live objects | `g_udt_live` (18 sites), `closure_is_live` (2), the kind in the count table (12) | a TYPE instance and a closure travel as ARR; not every map is counted |
| NONE by address | `none_texts`, `jdb_str_mark_none`, `jdb_typeof_str` | NONE in a `$` variable is the text "NONE" |
| NaN as NONE | `__typeof_f64`, ISNUM and ISNONE of F64 answers | EXITFUNC answers NaN |
| Memory probe | `jdb_val_ptr` (`copy_readable`) | OS.ARGS cells as punned pointers |
| f64 bits used as a pointer without a test | about 23 `IntToPtr(pun_f64_to_i64)` sites | as row 1 |
| Kind by name or shape | eight name-keyed cell-kind sets (`string_array_vars`, ...), `looks_like_key`, a field's kind by name across all TYPEs | the compiler infers what the value does not carry |

Most rows have one root: **a static F64 tag may carry pointer bits.** It
enters through `__array_set` without a tag, array literals with only
array-wide flags, FUNC answers as plain f64, and the uniform f64 ABI of
function references. Every reader in the table exists to undo that.

### Which of it is still reached

Since 41e219f7 (decision of 2026-12-01) `-c` refuses a DIM, a parameter
or a FUNC answer without `AS`, and a program that declares `AS VARIANT`
compiles in the VARIANT model of stage 5 (`variant_mode`). The "option A"
of the #1266 comments (VARIANT model as the default, `JDB_NO_VARIANT` to
leave it) is thereby in effect for every program that names a VARIANT;
untyped slots no longer exist.

Measured over the 524 programs of `tests/gate`, `tests/regression`,
`tests/native`, `tests/strict`, `lib`, `fluppi/rpg_demo.jdb`,
`jdb/emu/emu_run.jdb` and `tests/leak/leak_patterns.jdb` (without
`*_bad`): calls the code generator emits to a guessing helper, counted in
`--emit-ir`, then each program that has one compiled with `-c` (114, of
which 5 are refused).

| Helper | programs that compile | of them without `AS VARIANT` | calls |
|---|---|---|---|
| `__index_base` (bit range on an index base) | 44 | 22 | 395 |
| `__str_mark_none` (NONE by address) | 29 | 3 | 102 |
| `__val_is_udt` (table of live objects) | 22 | 6 | 133 |
| `__typeof_f64` (NaN as NONE) | 17 | 8 | 38 |
| `__typeof_str` (NONE by address) | 17 | 9 | 38 |
| `__hof_arg_tag` (equal bits) | 7 | 1 | 11 |
| `__val_ptr` (memory probe) | 6 | 2 | 14 |
| `__len_bits` (bit range) | 4 | 1 | 6 |
| `__bits_may_be_array` | 0 | 0 | 0 |

109 programs that compile still emit a guess, 45 of them without
`AS VARIANT` in the main file (an IMPORTed module may declare one).
Guesses inside runtime functions (`cell_kind`, `classify_elem` behind
`__arr_get_tagged`, the bridge converters) are not in this count; they
run wherever an untagged array cell is read.

So the strict rule removed the untyped slot, but not the guess: it lives
on in **cells** (arrays without `elem_tags`, `AS ARRAY` parameters), in
**NONE in a text** and in **TYPE instances without a tag**. That is what
stage 7 has to settle. `__bits_may_be_array` is no longer reached and can
go without a decision.

## What already carries its kind

- **Maps:** every entry has a 4-byte tag, every setter writes it.
- **Arrays:** `JdbArray` has an optional `int8_t* elem_tags`, allocated
  only by some writers; without it the array-wide flags plus the bit range
  decide.
- **TYPE members:** the store they sit in plus the compiler's kind letter.
  There is no letter for DATE or VARIANT (they come back as F64), and the
  instance has no tag of its own.
- **Runtime-tagged slots** (`runtime_tag`, the `{i64, i32}` answer of
  AS VARIANT FUNCs): stage 5 (#1266, slices 1 to 9).
- **The interpreter:** fully tagged. `Value` is 24 bytes (type, subtype,
  8-byte payload, heap pointer); `ArrayObj` is `vector<Value>`,
  `ObjectObj` a vector of key/value pairs.

The bridge drops kinds it has: `value_to_jdbarray` computes a tag per cell
and keeps them only for a mixed array (an all-integer array reads back as
F64); `value_to_jdbmap` and `jdrt_handle_to_hof_array` write a date as
F64. The runtime's array and map layouts are copied by hand into
`vm_bridge.cpp` four times.

## Measured: rows that the VM made are slow compiled

20,000 rows, 20 passes, `build_test/jdBasic.exe`, Windows, best of three.

| Case | -c | interpreter | -c per read |
|---|---|---|---|
| list of maps from `JSON.PARSE`, `rows[i]{"v"}` (1.2 M reads) | 2200 ms | 256 ms | 1.8 us |
| list of lists from `JSON.PARSE`, `grid[i][1]` (400 k reads) | 1225 ms | 86 ms | 3.1 us |
| list of maps built in the program (800 k reads) | 36 ms | 150 ms | 0.045 us |
| flat number array (400 k reads) | 2.7 ms | 56 ms | 0.007 us |

A `JSON.PARSE` answer stays a VM value behind a handle. Read from the code
(not profiled): each index step is a bridge call that looks the handle up
in a hash table (`value_store`), copies the element and stores the copy
under a new handle (`jdrt_val_arr_get`), which the frame sweep removes
again. No kind is guessed there; the cost is the handle. Only `JSON.PARSE`
was measured; CSVREADER and SQL.QUERY answers reach compiled code through
the same converters.

## Open choices

### 1. The cell of an untyped container (stage 7, #1268)

- **VM cells.** `AS ARRAY`, `AS DYNAMIC` and maps are compiled as the
  VM's `ArrayObj` / `ObjectObj`; a cell is a `Value` with its tag. The
  bridge hands values over without converting them, so `JSON.PARSE`
  answers are read in place. The four layout copies, the bit-range tests,
  `classify_elem` and the name-keyed kind sets go. Typed arrays
  (`AS INTEGER`, `AS DOUBLE`, ...) keep their flat form (decision 3):
  their kind is known when compiling. Costs: 24 instead of 8 bytes per
  untyped cell; `ObjectObj` looks a key up in a vector where `JdbMap` has
  an index, so a map read may get slower unless the VM's map gets one;
  every runtime function that writes `JdbArray` or `JdbMap` cells is
  rewritten; stage 6 counts `Value`s.
- **Tagged JdbArray.** `elem_tags` is always allocated (+1 byte per cell),
  every writer sets it, the bridge keeps the tags it computes, TYPE
  instances and closures get tags of their own. A smaller change, but the
  bridge still converts at every boundary: the JSON numbers above stay,
  unless `JSON.PARSE` converts the whole tree once. Two tagged container
  models then live side by side, and the four layout copies stay.

Neither is measured. Proposal: a prototype of VM cells behind a switch,
for arrays **and** maps (the slow case is a list of maps), measured
against the four rows above and `bench_maps` / `bench_numeric` of
`tests/variant/`; then go or stop, as for stage 4.

### 2. Order

Stage 6 (#1267) needs certain kinds and waits for stage 5. Stage 5
carries kinds in slots but not in cells. Open on stage 5: #1299 (text
cells of a temporary array never freed), #1300 (a cell walked out of a
temporary literal leaks without the VARIANT model), #1298 (destructuring
target read as a number without it), the `LAMBDA USE` capture leak; all
four `todo`. Proposal: those four, then the prototype of choice 1, then
stage 7, then stage 6.

### 3. Until then

- Fixes that would add a guess wait or become a compile refusal. Parked:
  the container registry of #1380 (branch `feat/container-registry`,
  +43 to 57 % on nested-row reads).
- #1180 stage 2 (kinds of typed places) takes only what `-c` can decide
  when compiling.
- #1388 (87335e93) reads a text handed to `AS INTEGER` as VAL reads it;
  decision 4 of #1261 says a value that does not convert raises an error.
  To be aligned with decision 4 when stage 2 (#1263) is done.

### 4. NONE in a `$` variable

A STRING slot holds a text; NONE from an absent key has no place in it.
Either `-c` refuses `s$ = m{"k"}` without a conversion (`?? ""`, `CSTR$`),
as decision 4 asks for a VARIANT into a typed slot, or a `$` variable
becomes able to hold NONE. The first matches decision 4 and removes
`none_texts`.

Decided 2026-12-20 (#1394), replacing both: a text variable never holds
NONE. The store of NONE into a text slot makes the empty text, in the
interpreter and in compiled code, decided by the value's tag at the
store. `none_texts` and `jdb_str_mark_none` are gone; `-c` still refuses
the literal `NONE` into a text variable.

### 5. TYPE instances

`g_udt_live` tells a TYPE instance from an array with the same tag.
Either an instance gets a tag of its own (JD_TAG_OBJ), set where `NEW` or
the constructor makes it, or it becomes a VM object under choice 1. Both
remove the table; the first is possible before stage 7.

## Decisions asked for

| # | Question | Options | Measured | Not measured | Proposal |
|---|---|---|---|---|---|
| 1 | Cell of an untyped container | VM cells / tagged JdbArray | JSON rows 1.8 to 3.1 us per read today vs 0.045 us for compiled rows; guess sites per helper | either option; map lookup cost of `ObjectObj` | prototype VM cells for arrays and maps behind a switch, then go or stop |
| 2 | Order | as proposed / stage 7 first | stage 6 blocked by stage 5 (#1267 comments) | - | #1298-#1300 + USE leak, prototype, 7, 6 |
| 3 | Guessing fixes meanwhile | park / allow | registry +43 to 57 % | - | park; compile-time refusals only |
| 4 | NONE into `$` | refuse at `-c` / `$` holds NONE | `__str_mark_none` in 29 programs (3 without VARIANT) | how many programs a refusal hits | refuse, with a sweep first |
| 5 | TYPE instance tag | own tag now / with choice 1 | `__val_is_udt` in 22 programs | cost of the tag | own tag now |
