# Cells carry their kind: what is left to decide

Trakr #1390. Belongs to epic #1261 (`doc/design/variant_native_plan.md`),
whose decisions 5 ("VARIANT compiled as the VM Value") and 7 ("one
container model") already say that every value carries its kind. This note
is the inventory those two stages need, with measured numbers, and the
choices still open inside them.

## The rule

A compiled program never decides what a value is from its bits, a range,
an address or a table of live objects. The kind travels with the value
from where it is made, or `-c` refuses the program.

## Where compiled code guesses today

Counted on main at 68a45cbd (2026-12-04), read-only survey of
`src/llvm_codegen.cpp`, `src/jdb_runtime.cpp` and `src/vm_bridge.cpp`.

| Guess | Sites | Main cause |
|---|---|---|
| Bit range `4096 <= bits < 2^47` taken as a pointer | `bits_look_ptr`, `bits_may_be_ptr`, `bits_look_like_ptr` and about 20 inline tests (runtime 6 callers + 11 inline, bridge 2, codegen 5 helpers) | a container carried under the static tag F64 |
| Cell found by equal bits | `jdb_array_classify_elem` (6 callers), `__hof_arg_tag` | per-cell tags missing or lost |
| Table of live objects | `g_udt_live` (18 sites), `closure_is_live` (2), the rc table's `kind` (12) | a TYPE instance and a closure travel as ARR; maps not all counted |
| NONE by address | `none_texts`, `jdb_str_mark_none`, `jdb_typeof_str` | NONE in a `$` variable is the text "NONE" |
| NaN as NONE | `__typeof_f64`, ISNUM/ISNONE on F64 answers | EXITFUNC answers NaN |
| Memory probe | `jdb_val_ptr` (`copy_readable`) | OS.ARGS cells as punned pointers |
| Unchecked pun, f64 bits used as a pointer | about 23 `IntToPtr(pun_f64_to_i64)` sites | as row 1, without a test |
| Kind by name or shape | eight name-keyed cell-kind sets (`string_array_vars`, ...), `looks_like_key`, field kind by name across all TYPEs | the compiler infers what the value does not carry |

Most rows have one root: **a static F64 tag may carry pointer bits.** It
enters through untyped slots and parameters, `__array_set` without a tag,
array literals with only array-wide flags, FUNC answers as plain f64, and
the uniform f64 ABI of function references. Every reader in the table
exists to undo that.

## What already carries its kind

- **Maps:** every entry has a 4-byte tag, every setter writes it.
- **Arrays:** `JdbArray` has an optional `int8_t* elem_tags`, allocated
  only by some writers; without it the array-wide flags plus the bit range
  decide.
- **UDT members:** the store they sit in plus the compiler's kind letter.
  No letter for DATE or VARIANT (they come back as F64); the instance
  itself has no tag of its own.
- **Runtime-tagged slots** (`runtime_tag`, the `{i64, i32}` answer of AS
  VARIANT FUNCs): stage 5 (#1266, slices 1 to 9) routes untyped and
  VARIANT values through them.
- **The interpreter:** fully tagged; `Value` is 24 bytes (type, subtype,
  8-byte payload, heap pointer), `ArrayObj` is `vector<Value>`.

The bridge drops kinds that it has: `value_to_jdbarray` computes a tag per
cell and keeps them only for a mixed array (an all-integer array reads
back as F64); `value_to_jdbmap` and `jdrt_handle_to_hof_array` write a
date as F64. The runtime's array and map layouts are copied by hand into
`vm_bridge.cpp` four times.

## Measured: values the VM made are slow compiled

20,000 rows, 20 passes, `build_test/jdBasic.exe`, Windows, best of three.

| Case | -c | interpreter |
|---|---|---|
| list of maps from `JSON.PARSE`, `rows[i]{"v"}` (1.2 M reads) | 2200 ms | 256 ms |
| list of lists from `JSON.PARSE`, `grid[i][1]` (400 k reads) | 1225 ms | 86 ms |
| list of maps built in the program (800 k reads) | 36 ms | 150 ms |
| flat number array (400 k reads) | 2.7 ms | 56 ms |

A `JSON.PARSE` answer stays a VM value behind a handle. Each index step is
a call into the bridge that looks the handle up in a hash table
(`value_store`), copies the element and stores the copy under a new handle
(`jdrt_val_arr_get`); the frame sweep removes it again. No kind is guessed
there, but compiled code reading JSON, CSVREADER or SQL.QUERY results is
9 to 14 times slower than the interpreter, and 40 to 60 times slower than
the same rows built in compiled code.

## Open choices

### 1. The cell of an untyped container (stage 7, #1268)

- **A. The VM's containers.** `AS ARRAY`, `AS DYNAMIC` and maps compiled
  as `ArrayObj` / `ObjectObj`; a cell is a `Value` (24 bytes) with its
  tag. The bridge hands values over unconverted, so `JSON.PARSE` answers
  are read in place. The four layout copies, the bit-range tests,
  `classify_elem` and the per-site kind sets go. Typed arrays
  (`AS INTEGER`, `AS DOUBLE`, ...) keep their flat unboxed form
  (decision 3): their kind is known when compiled, no tag needed.
  Cost: 24 instead of 8 bytes per untyped cell; every runtime function
  that writes `JdbArray` cells is rewritten; the counting rule of stage 6
  counts `Value`s.
- **B. `JdbArray` with a tag on every cell.** `elem_tags` always
  allocated (+1 byte per cell, +12.5 %), every writer sets it, the bridge
  keeps the tags it computes, TYPE instances and closures get tags of
  their own. Smaller change, but the bridge still converts at every
  boundary (the JSON numbers above stay, or `JSON.PARSE` converts the
  whole tree once), and two tagged container models live side by side.

Neither is measured yet. Proposed as for stage 4: a prototype of A for
arrays behind a switch, measured against the four rows above, bench_maps
and bench_numeric of `tests/variant/`, then go or stop.

### 2. Order

Stage 6 (#1267) waits for stage 5, and stage 5 carries kinds in slots but
not yet in cells. Choice 1 decides the cell. Proposed order: finish stage
5 (open: #1299, the USE capture leak), the prototype of choice 1, then 7,
then 6 on top of certain kinds.

### 3. Until then

Fixes that would add a guess wait or become a compile refusal. Parked:
the container registry of #1380 (branch `feat/container-registry`,
+43 to 57 % on nested-row reads). #1180 stage 2 (kinds of typed places)
takes only the part that `-c` can decide when compiling.

### 4. NONE in a `$` variable

A STRING slot holds a text, so NONE from an absent key has no place in
it. Either `-c` refuses `s$ = m{"k"}` without a conversion (`?? ""`,
`CSTR$`), as decision 4 asks for VARIANT into a typed slot, or `$`
variables become VARIANT-capable. The first matches decision 4.
