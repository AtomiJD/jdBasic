# -c on one value model: VARIANT and counting by rule

Trakr epic #1261, stages #1262 to #1269 in this order. Decided 2026-11-30.

## Why

The compiled backend guesses twice where the interpreter decides nothing:

- **What a value is.** A variable without a type can be a double, an
  integer, a pointer punned into a double, a runtime-tagged value, a VM
  handle, a native map or an implicit matrix row; the code generator infers
  which from the context. Most bugs the squad and the hunt find since
  September are this inference going wrong ("a number from an array cell
  assigned to an untyped variable", "a map in a cell of DIM list[n]").
- **Who owns a container.** The interpreter's `Value` counts what it holds
  on every copy. The native side counts in a side table, and which slots
  count is decided by AST pre-passes (child owners, banned names, owned
  strings, fresh_flat, pinning, adoption, count flags). Each pre-pass is a
  guess about where a value can escape: too careful leaks, too bold frees
  early. On 2026-11-30 each use-after-free fixed exposed the next one.

Of 1242 commits since 2026-09-01, 272 are about `-c` and 136 about counts,
leaks and freed memory. The code generator is 25,500 lines; the
interpreter's compiler and VM 6,100.

## Decisions

1. **`VARIANT` is a type.** `DIM v AS VARIANT` holds any value: a number,
   a text, a truth value, a date, an array, a map, NONE. In the interpreter
   it changes nothing (every value already is one). Compiled, it is the
   VM's own `Value`: the same tag, the same payload, the same count, the
   same operators, so a VARIANT computes exactly what the interpreter
   computes.
2. **No `AS` means VARIANT**, as in VB6: a `DIM` without a type, an untyped
   parameter, an untyped FUNC answer, a cell of `AS ARRAY` / `AS DYNAMIC`, a
   value read out of a map. `-c` stays STRICT and EXPLICIT: every variable
   is declared; VARIANT is what an undeclared type is, not a way around
   the declaration.
   **Amended 2026-12-01:** for `DIM` this goes further. Under `-c` a `DIM`
   names its type: `DIM x` and `DIM x = 0` are compile errors, also in an
   IMPORTed module, and a value whose kind is not known is declared
   `DIM x AS VARIANT`. Nothing is inferred from the initializer. The same
   holds for a parameter and a FUNC answer: each names its type, a name
   ending in `$` being a STRING. The interpreter stays loose. The sources
   compiled with `-c` are listed in `tools/native_sources.txt`; everything
   else is interpreter-only, and the parity sweep compiles only that list.
   A LAMBDA parameter and a FOR EACH variable take the element type of the
   collection when that is declared, else they are VARIANT: a rule with a
   declared source, not an inference.
3. **Typed stays fast.** `AS INTEGER`, `AS DOUBLE`, `AS BOOLEAN`, `AS STRING`,
   `AS DATE` and typed arrays keep their unboxed native form.
4. **A VARIANT into a typed slot is a checked conversion.** `DIM n AS
   INTEGER = row{"qty"}` compiles with a warning (`row{"qty"}` is a VARIANT;
   use CINT() to say what you expect) and converts at run time; a value
   that does not convert raises an error TRY catches. Never a crash, never
   a silently wrong value. `CINT`, `CDBL`, `CSTR$`, `CBOOL` and the like
   silence the warning: the developer said what the data is.
   **2026-12-01:** a variable that holds numbers and is filled from a map
   or another VARIANT source is declared with its number type, and the
   read says so: `DIM attempts AS INTEGER = CINT(opts{"attempts"})`, not
   `AS VARIANT`. VAL never crashes: a text that is no number, or a value
   VAL cannot read, answers 0.
5. **A `FOR` counter without `DIM` is INTEGER**, or DOUBLE when a bound or
   the step is not whole.
6. **Counting by one rule.** Every slot that can hold a container (an
   ARRAY, MAP, STRING or VARIANT variable, a cell, a map field, a parameter,
   a temporary that lives past its expression) owns one count: storing
   counts the new value, overwriting and leaving the scope let go of the
   old one. Nothing is pinned, adopted or guessed. The side table, the
   child-owner, owned-string and escape pre-passes, fresh_flat and the
   count flags go.
7. **One container model.** Compiled arrays and maps become the VM's
   containers, so the bridge hands values over without converting them.

`AS DYNAMIC` keeps its meaning, an array of VARIANT cells.

## NONE

Today `0 = NONE`, `"" = NONE` and even `"x" = NONE` are TRUE, so testing a
missing map key with `m{"k"} = NONE` is wrong for a key that holds 0 or a
text; the repository avoids the comparison (3 uses against 361 of `ISNONE`
and `TYPEOF(...) = "NONE"`).

8. **Equality with NONE is identity.** `x = NONE` is TRUE exactly when `x`
   is NONE; `x <> NONE` is its negation. `0 = NONE`, `"" = NONE` and
   `"x" = NONE` are FALSE.
9. **Arithmetic and joining stay as VB6 treats Empty.** `NONE + 1` is 1,
   `"a" + NONE` is `"a"`, `NONE < 1` orders NONE as 0.
10. **A declaration without a value still starts as 0.** `DIM v` and
    `DIM v AS VARIANT` start as 0, not NONE, so `DIM count` followed by
    `IF count = 0` keeps working under rule 8.
11. **Both backends alike.** Compiled, NONE is the VM's NONE, carried by a
    VARIANT; a missing map key reads NONE; PRINT shows NONE.

## Stages

Each stage is measured and can be reverted on its own. Every stage ends
with the gate, every `tests/gate` and regression file on both backends and
under `JDB_RC_POISON=1`, the library selftests on both backends and the
leak check.

1. **The VARIANT type** (front end): keyword, `AS VARIANT` in DIM,
   parameters and FUNC answers, reference paragraph, HELP, tests written
   from the reference. Interpreter: no change in behaviour. `-c`: VARIANT
   is accepted and, for now, compiled like an untyped variable.
2. **The warnings**: a VARIANT (or an untyped expression) into a typed
   slot without a conversion function warns; the conversion at run time
   raises a catchable error. Counted over the repository: how many places
   warn.
3. **FOR counters** typed by decision 5.
   **NONE** (#1270): equality is identity, decisions 8 to 11, both backends.
4. **Prototype and measurement** of decision 6 for arrays and maps behind a
   switch: the leak patterns, the four gate suites under poison and three
   benchmarks (a numeric loop, a loop over maps, the compiled HTTP server)
   against today. Go or stop for stage 6 on the numbers.
5. **VARIANT compiled as the VM `Value`**: untyped variables, parameters,
   answers and cells go through it; the inference of untyped values in
   the code generator goes.
6. **Counting by rule** for every slot kind; the side table and the
   pre-passes go.
7. **One container model**: compiled arrays and maps are the VM's.
8. **Migration and clean-up**: squad and hunt programs, `jdb/` samples
   that compile today, the native guide, release notes; tickets of the old
   behaviour closed against this epic.

## Dropped

- Keeping the current model and hardening it by more pre-passes: every
  pass so far moved the boundary of the guess, not the guess itself.
- Inferring a type from an initializer (`DIM n = 0` as INTEGER): a second
  rule beside VB6's, and the value assigned later decides otherwise.
