# CELLS: a sheet of cells that compute themselves

`lib/cells.jdb` holds cells by address (`A1`, `AB12`), each a constant or a
formula. A formula is a jdBasic expression in which cell references, ranges
and names stand for their values, written the way Excel writes them:
`=SUM(A1:A10) * 1.19`. Setting a cell recalculates only the cells that read
it, directly or through others, in an order where every cell comes after the
cells it reads. It has no window and needs none: the same sheet runs in a
script, on a server, on a board, and under jdSheet and the notebook views
that are built on it.

Stands in for: the formula engines of `formulas`, `pycel` and the formula
side of `openpyxl`.

## Quick start

```basic
IMPORT CELLS

DIM s = CELLS.NEW()
CELLS.SET(s, "A1", "120")
CELLS.SET(s, "A2", "80")
CELLS.SET(s, "A3", "=SUM(A1:A2)")
CELLS.SET(s, "B1", "0.19")
CELLS.NAME(s, "vat", "B1")
CELLS.SET(s, "A4", "=ROUND(A3 * (1 + vat), 2)")
PRINT CELLS.GET(s, "A4")            ' 238

CELLS.SET(s, "A2", "100")           ' A3 and A4 follow
PRINT CELLS.TEXT$(s, "A4")          ' 261.8

CELLS.SET(s, "C1", "=SORT([3, 1, 2])")
PRINT CELLS.RANGE(s, "C1:C3")       ' [1, 2, 3]: the answer spilled down
```

## API

| Call | Answers |
|---|---|
| `CELLS.NEW()` | an empty sheet, a map the caller holds |
| `CELLS.SET(sheet, ref$, source$)` | sets a cell: `"=..."` a formula, else a constant (a number, `TRUE`, `FALSE`, or text as it is); `""` clears it; recalculates what reads it |
| `CELLS.GET(sheet, ref$)` | the value: a number, a truth value or a text; 0 for an empty cell or one with an error |
| `CELLS.TEXT$(sheet, ref$)` | what the cell shows: its value as text, or `#ERR`, `#REF`, `#CYCLE`, `#SPILL` |
| `CELLS.STATE$(sheet, ref$)` | `""` for an empty cell, `"ok"`, or the error |
| `CELLS.MESSAGE$(sheet, ref$)` | why a cell shows its error: the message, the cell read, the way round a cycle, the cell in the way of a spill |
| `CELLS.SOURCE$(sheet, ref$)` | the source as it was set |
| `CELLS.RANGE(sheet, "A1:C3")` | the values of a range: an array for a row or a column, rows of arrays for a block |
| `CELLS.NAME(sheet, name$, ref$)` | gives a cell a name formulas use in its place |
| `CELLS.READS(sheet, ref$)` | the cells a cell's formula reads |
| `CELLS.READERS(sheet, ref$)` | the cells whose formulas read it |
| `CELLS.FILLED(sheet)` | the cells that have a source |
| `CELLS.REFS(range$)` | the cells of a range as rows of addresses: `[["B2", "C2"], ["B3", "C3"]]` for `B2:C3`, `[["D7"]]` for one cell |
| `CELLS.REF$(text$)` | `A1` in upper case without `$` markers, or `""` when the text is no cell |
| `CELLS.AT$(col, row)` | the address of column `col` (1 is A) and row `row` |
| `CELLS.CONFIG` | the tuning numbers: `max_spill_cells` (100000) |
| `CELLS.TUNE(name$, value)` | sets a tuning number |
| `CELLS.SET_INPUT(sheet, ref$, source$)` | sets a cell and marks it as an input that a caller may set from outside |
| `CELLS.IS_INPUT(sheet, ref$)`, `CELLS.INPUTS(sheet)` | whether a cell is an input; the inputs by row and column |
| `CELLS.CODE(sheet, code$, [trusted])` | the code tab: FUNCs and SUBs every formula may call; screened like a formula unless `trusted`, refused with an error when it does not pass; the cells that call its FUNCs compute again |
| `CELLS.CODE$(sheet)` | the code tab as it was set |
| `CELLS.WRITE$(sheet)`, `CELLS.SAVE(sheet, path$)` | the sheet as `.jdsheet` text, or into a file |
| `CELLS.READ(text$, [trusted])`, `CELLS.LOAD(path$, [trusted])` | a sheet from `.jdsheet` text or a file, every cell computed once |

## The .jdsheet file

A sheet is text, one row per cell in the order of rows and columns, so a
change shows as a change of one line in `git diff`:

```
' jdsheet 1
INPUT B1: 2600
A2: Rent
B2: 950
B3: 420
B4 = SUM(B2:B3)
B5 = income - B4
B6 = Half(B5)
NAME income = B1
CODE
FUNC Half(x)
    RETURN x / 2
ENDFUNC
```

- `REF: text` is a constant, everything after the colon and one space as
  it is; `REF = expression` is a formula.
- `INPUT` in front marks an input; `NAME name = REF` names a cell.
- After a row `CODE`, the rest of the file is jdBasic: the FUNCs and SUBs
  the formulas may call.
- Rows starting with `'` and blank rows are ignored. Values are not
  stored: loading computes them.
- The code of a file is screened like a formula unless `trusted` is given:
  a sheet someone sent does not run `KILL` or `OS.EXEC` when it is opened.

## The command line

`tools/cells_cli.jdb` runs a sheet without a window, on Windows, Linux
and macOS:

```
jdbasic tools/cells_cli.jdb run   budget.jdsheet --set B4=100 --get B5:B7
jdbasic tools/cells_cli.jdb check budget.jdsheet
```

- `run` sets the inputs named by `--set CELL=value` (a constant, or a
  formula after `=`) and prints each `--get` range a row per line, the
  cells of a row separated by a tab, as the cells show them. Without
  `--get` it prints every cell with a source as `A1<tab>text`.
- `--set` takes only cells the sheet marks `INPUT`; any other is refused
  with the inputs named.
- `check` exits 1 when a cell shows an error and names each one with its
  reason on stderr; it prints `ok` and the count otherwise.
- `--trust` lets the code tab use file, process and network calls.
- Exit codes: 0 fine, 1 a printed or checked cell shows an error, 2 a
  usage error or a sheet that does not load.

## Notes

- **References** are `A1` to `ZZZ...`, with or without `$` markers, in any
  case. A range `A1:C3` reads as an array: one row or one column is a flat
  array, a block is an array of rows. A word followed by `(` is a call, so
  `LOG10(100)` stays the builtin and is no cell.
- **Errors per cell.** A formula that fails shows `#ERR` with the message;
  a cell that reads a cell with an error shows `#REF`; the cells of a cycle
  show `#CYCLE` and the way round (`B1 -> B2 -> B3 -> B1`); an array answer
  that would write over a cell with a source of its own shows `#SPILL`. The
  rest of the sheet recalculates. Errors go when their cause goes.
- **Spill.** A formula that answers an array fills its cell and the cells
  below; rows of arrays fill down and to the right. Formulas may read the
  spilled cells. A new answer takes back what the old one spilled.
- **The screen.** A formula may call builtins, but no file, process,
  network, window, sound or module call (`OS.`, `FILE.`, `HTTP.`, ...) and
  none of `KILL`, `EXECUTE`, `EVAL`, `SHELL`, `DECLARE`, the writers and the
  like: such a formula shows `#ERR` and does not run. A word that is neither
  a cell, a name, a keyword nor a call is an error too (`unknown name:
  RATE`), where the interpreter would read it as NONE. Words inside a text
  literal are text.
- **Formulas are interpreted**, also in a compiled program: the answer is
  computed in the program's VM with `EXECUTE` and `EVAL`, and only single
  values come out of it.
- **The code tab** is defined in the program's VM with `EXECUTE`: its FUNCs
  share names with the program's own, so a sheet's FUNC of the same name as
  one of the program replaces it. Give a sheet's FUNCs names of their own.
- Not yet: notebooks (#1161), pictures as values (#1162), CSV and xlsx
  (#1163).

## Speed

The sheet is a map of maps in jdBasic and every formula a translation and
an `EVAL`. Measured on the Windows development machine, 2026-11-29:

| Work | interpreted | `-c` |
|---|---|---|
| set a constant that one formula reads | 0.09 ms | 0.07 ms |
| a chain of 100 formulas, each reading the one above, changed at the top | 8 ms | 9 ms |
| a new `=SUM(A1:A1000)` over 1000 constants | 123 ms | 33 ms |

A range is read by writing its values into the formula, so a formula over
thousands of cells costs in proportion. A sheet of a few thousand formulas
recalculates within a second; it is not meant for the hundreds of
thousands a spreadsheet program holds.
