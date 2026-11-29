# Cells: a living sheet and a notebook on one engine

Trakr epic #1169, build tickets #1157 to #1168.

One engine, `lib/cells.jdb`, holds cells of jdBasic code, the dependencies
between them and their values. Two kinds of documents sit on it: a sheet
(cells in a grid, `.jdsheet`) and a notebook (cells in a column, Markdown
with `jdb` blocks). The engine has no user interface and runs wherever
jdBasic runs: Windows, Linux, macOS, a server, a board. Every window is an
attachment on top of it, Windows first, other platforms when they get a GUI
library.

## Decisions

1. **Engine first, then the notebook, then the grid.** The notebook needs
   no new control; the grid needs an editable cell table in FORMS that does
   not exist yet.
2. **No `FORM.*` in the engine.** `lib/cells.jdb` takes text and answers
   values. A GUI, the command line and a server are its callers.
3. **Formulas in Excel notation for references, jdBasic for everything
   else.** `=SUM(A1:A10) * 1.19` is translated to
   `SUM(RNG("A1:A10")) * 1.19`; a range is an array, so every array
   builtin works on it (`=SORT(B2:B50)`, `=MATMUL(A1:C3, E1:E3)`).
4. **Excel exchange is values only.** CSV and xlsx in and out through
   `CSVREADER`/`CSVWRITER` and `lib/xlsx.jdb` (`READ`, `WRITE`); formulas
   are never translated either way.
5. **Formulas are interpreted, also in a compiled program.** In a `-c`
   program `EVAL`/`EXECUTE` run in a VM of their own; the whole sheet lives
   there and the compiled program only hands text in and values out.
   `REACT_BIND` is not used: the engine keeps its own graph.
6. **Code from a document is screened.** Formulas never run file, OS,
   network, `DECLARE`, `EXECUTE` or GUI calls. The code tab of a sheet and
   the blocks of a notebook run them only with `--trust` (command line,
   server) or after a confirmation when a GUI opens a file it did not
   write. The screen is the one `tools/synthgen.jdb` uses
   (`UnsafeReason$`), moved into the engine.

## The engine

- **Cells.** A cell has an address (`B3`) or a name, its source text and
  its value. Formula cells start with `=`; anything else is a constant
  (number, text, date). `INPUT B2 = 4` marks an input that a caller may
  set.
- **Graph.** References are read from the translated formula text
  (A1 addresses, ranges, names). Changing a cell recalculates only the
  cells that depend on it, in topological order.
- **Errors per cell.** Each cell is evaluated in `TRY`. A failure becomes
  the value `#ERR` with `ERRMSG$`; a cell that reads an error shows
  `#REF`. A cycle is found when a cell is set: every cell on it shows
  `#CYCLE` with the path, the rest recalculates.
- **Spill.** A formula that answers an array fills the cells below and to
  the right; if one of them holds something, the formula cell shows
  `#SPILL`.
- **Code tab.** FUNCs written in a sheet's code part are callable from
  every cell. Changing one recalculates its callers.
- **Budget.** A recalculation that takes longer than `recalc_notice_ms`
  reports progress to its caller and goes on.

## Files

- **Sheet, `.jdsheet`:** text, one row per filled cell
  (`B3 = A3 * 1.19`, `INPUT B2 = 4`, `NAME rate = B2`), then a `CODE`
  section with the FUNCs. Values are not stored; they are recalculated on
  load. git shows a meaningful diff.
- **Notebook, `.md`:** Markdown with fenced `jdb` blocks. `cells run`
  writes each block's output into a fenced `output` block right below it
  and replaces that block on the next run. A block's dependencies are the
  names it reads that an earlier block writes; changing a block reruns the
  blocks that read its names, so "run all" and "run from the top" give the
  same result.
- **Pictures.** `CHART.LINE(range)`, `CHART.BAR(range)` and
  `CHART.SCATTER(xs, ys)` answer a PNG path made through SVG and
  `SVG.WRITEPNG` (`lib/raster.jdb`), without a window. A sheet shows it in
  the cell, a notebook links it below the block.

## Without a window: `tools/cells_cli.jdb`

```
jdbasic tools/cells_cli.jdb run    sheet.jdsheet [--set B2=6 ...] [--get D2:D12] [--csv out.csv]
jdbasic tools/cells_cli.jdb run    notes.md                     (writes the outputs back)
jdbasic tools/cells_cli.jdb check  notes.md | sheet.jdsheet (exit 1: a stored output is stale, or a cell shows an error)
jdbasic tools/cells_cli.jdb serve  sheet.jdsheet --port 8100    (GET /cell/D2, POST /input/B2)
```

The tool is not `tools/cells.jdb`: a script of that name would find itself
for `IMPORT CELLS`. A sheet stores no values, so `check` of a sheet fails
on cells that show an error; a notebook stores its outputs and fails when
they come out otherwise. `--set` takes only cells marked `INPUT`.
`--csv` comes with CSV exchange (#1163).

`--trust` lets the code part and notebook blocks use file, OS and network
calls. `check` belongs in CI: a notebook whose stored results no longer
come out the same fails.

## Views

- **Notebook in the browser:** `cells_cli serve notes.md` shows the
  notebook on 127.0.0.1 with a token; blocks run and save from the page,
  on Windows, Linux and macOS alike. jdTexti stays a lean Notepad
  replacement and gets no notebook of its own; at most an optional menu
  entry opens a notebook in the browser view.
- **jdSheet (Windows):** a grid on a new editable FORMS cell control, a formula bar,
  the code tab, CSV/xlsx import and export, and on a click the cells a
  cell reads and the cells that read it.

## Tuning (in `CELLS.CONFIG`, never in code)

| name | default | what |
|---|---|---|
| `recalc_notice_ms` | 200 | progress is reported above this |
| `max_spill_cells` | 100000 | larger array answers show `#SPILL` |
| `chart_width`, `chart_height` | 640, 360 | picture size |
| `serve_port` | 8100 | `cells serve` default |
| `notebook_output_lines` | 200 | longer outputs are cut with a note |

## Dropped

- Translating Excel formulas: no end to it; values are enough.
- `REACT_BIND` as the engine: no cycle detection, no per-cell errors, no
  selective recalculation.
- Several views on one engine over the Node Bus: later, as its own ticket.
