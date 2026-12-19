---
name: jdbdesk
description: Test and inspect a native Windows window as text instead of screenshots - lib/desk.jdb reads a window as one line per control (role, name, value, state, box) and clicks, fills, picks, presses keys and types through window messages, and through Windows UI Automation on a build with the UIA flag. Use whenever a desktop program has to be checked, clicked through, filled in or verified (a FORM.* program, a VB6 program, a dialog or message box, an Access form, an Excel window, any Windows application), before reaching for a screenshot. Never moves the real mouse or uses the real keyboard, and the window needs no focus. Windows only.
---

# jdbdesk - a native window as text

A screenshot costs a round per step and the text in it is read approximately.
`lib/desk.jdb` (module `DESK`, page `lib/desk_lib_readme.md`) gives the window
as exact text in a few milliseconds and acts on it by role and name. The rule
is the one of `jdbweb`:

**Write the whole check as one jdBasic program. Read text. Take a picture only
when a check failed and the text does not explain why.**

## The loop

1. **Look once.** Print `DESK.SNAPSHOT$(win)` to learn the roles and names.
2. **Write the test** as one program: act, wait, compare, print PASS or FAIL
   per check.
3. **Run it once.** Read only its output.
4. **On FAIL:** print `DESK.SNAPSHOT$` or `DESK.AREA$` of the spot;
   `DESK.SHOT(win, path$)` only if the text is not enough, then `Read` the PNG.

## Skeleton

```basic
IMPORT DESK

DIM pid AS INTEGER = OS.SPAWN("D:/path/app.exe", [])
DIM win AS INTEGER = DESK.WINDOW("Task List", 5000)
DIM failed AS INTEGER = 0
IF win = 0 THEN
    failed = 1
    PRINT "FAIL: no window; open are"
    PRINT DESK.WINDOWS$()
ELSE
    TRY
        DESK.FILL(win, "textbox", "Task", "Buy milk")
        DESK.CLICK(win, "button", "Add")
        IF NOT DESK.WAIT_TEXT(win, "item " + CHR$(34) + "Buy milk", 3000) THEN
            failed = failed + 1
            PRINT "FAIL add:"
            PRINT DESK.SNAPSHOT$(win, 60)
        ENDIF
    CATCH
        failed = failed + 1
        PRINT "ERROR: "; ERRMSG$
        PRINT DESK.SNAPSHOT$(win, 60)
    ENDTRY
    DESK.DISMISS(win)
    IF NOT DESK.WAIT_GONE(win, 3000) THEN PRINT "the window stayed open, pid "; pid
ENDIF
PRINT IIF(failed = 0, "PASS", "FAILED " + STR$(failed))
```

A program the test started is closed by the test, on every path: `DISMISS`,
then `WAIT_GONE`. If it stays (a "save changes?" dialog), answer the dialog
or end that one process by the pid `OS.SPAWN` gave. Never end a program by
its name: the same program may be open with someone's work in it.

## What to call

| Need | Call |
|---|---|
| a window by a part of its title | `WINDOW(title_part$, [timeout_ms], [class$], [pid])` |
| which windows are open | `WINDOWS$([pid])` |
| the process of a window, to stay inside the program the test started | `PROCESS(win)`, then `pid` in `WINDOW` and `WINDOWS$` |
| the window as lines | `SNAPSHOT$(win, [limit])` |
| a rectangle of the screen, with boxes | `AREA$(win, x, y, w, h)` |
| the control and pixel color at a point | `AT$(x, y)` |
| what one control holds | `VALUE$(win, role$, [name$], [nth])` |
| act by role and name | `CLICK`, `FILL`, `CHOOSE` |
| a key, also `Shift+` / `Ctrl+` | `KEY(win, key$, [role$], [name$])` |
| typing character by character | `TYPE_TEXT(win, text$, [role$], [name$])` |
| wait for the window, never `SLEEP` | `WAIT_TEXT`, `WAIT_GONE` |
| a dialog or message box that came up | `WINDOW(title$, 5000, "#32770")` |
| a picture, last resort | `SHOT(win, path$)` |

`FILL` replaces what a field holds in one step. `TYPE_TEXT` adds at the caret
and lets the program react to every character (search-as-you-type, input
masks). A field without a label has an empty name: reach it with `nth`.

## Which windows it reads

- **By messages (every build):** windows made of Win32 controls: `FORM.*`
  programs, VB6 programs, classic dialogs, message boxes. About a millisecond
  per read.
- **By UI Automation (build flag `UIA`):** programs that draw their own
  controls and publish them to screen readers: Office, modern Windows
  programs. Tens of milliseconds per read, an Excel window under a second.
  `DESK.SOURCE("auto")` is the start value and switches by itself when
  messages find a surface they cannot look into.
- **Not at all:** `SCREEN`, `GL` and ImGui windows, games: `jdbeyes`. A page
  in a browser: `jdbweb`.

`UIA` is in the full pack that is installed on the machines here, not in the default flags. Ask the build first:

```basic
IF NOT OS.FEATURE("UIA") THEN PRINT "this build reads Win32 controls only"
```

A window that shows as one line with a class name, or as nothing, needs the
flag: build with `FORMS UIA` added to the base flags (skill `jdbbuild`) and
run the test with that binary.

## Office

Ask Atomi before opening Excel or Access, and before touching a real customer
file. Work on an instance the test started itself and on a scratch file.

- **Access:** a form gives its text boxes, check boxes and buttons. A text
  box is named by section and control name (`"Detail Section, txtCustomer"`,
  in the language of the installation), not by the label before it. `FILL`
  and `CLICK` work. Event code does not run in a database that is not
  trusted, whoever clicks; never change trust settings to get around it.
- **Excel:** cells read as `cell "B2" value="..."`. `CLICK` on a cell selects
  it. **Write a cell through COM** (`Range("B2").Value`), not through DESK.
- **Never `UIA.ACT(id, "invoke")` on a cell:** it starts editing, and Excel
  then refuses every COM call. `DESK.KEY(win, "Escape")` ends the edit.
- Read results back through COM where a value has to be exact; the window
  shows the formatted text.
- **A VBA form (UserForm)** reads with its text boxes, labels and buttons.
  `FILL` sets a text box. `CLICK`, and `KEY` or `TYPE_TEXT` with a role,
  raise on it: a press or a focus through UI Automation makes Office fail in
  its forms library. Press `DESK.KEY(form, "Enter")` or `"Escape"` without a
  role. A modal form blocks the COM call that opened it, so a second process
  has to answer it.
- **After `xl.Quit()` call `RELEASEALL`.** Excel stays in memory as long as
  the program holds one of its objects. Keep `DESK.PROCESS(xl.Hwnd)` from the
  start and find dialogs with it: `DESK.WINDOW(title$, 5000, "#32770", pid)`.

## Exploring live through the MCP

The MCP server runs the installed jdBasic. Check that it knows the module
(`IMPORT DESK`) and, for Office, the flag (`OS.FEATURE("UIA")`); if not, run
programs with a binary from the repo instead. Where it does, a window stays
open between `jdb_eval` calls and can be explored step by step:

```basic
IMPORT DESK
DIM win AS INTEGER = DESK.WINDOW("Task List", 5000)   ' first call
PRINT DESK.SNAPSHOT$(win, 80)                          ' any later call
```

## Traps

- **`IMPORT DESK` cannot load:** the runtime is older than the module. Run
  with `JDBASIC_PATH=<repo>/lib`, or use `build_test/jdBasic.exe` from the
  repo root.
- **A click returns before the program reacted**, also when it answers with a
  message box. Wait with `WAIT_TEXT`, find the box with
  `WINDOW(title$, 5000, "#32770")`.
- **A window of the test's own program** (a `FORM.*` window opened in the same
  program) only works on its messages inside `FORM.DOEVENTS()`: pump it in the
  test's own wait loop, `WAIT_TEXT` does not. Held keys (`Shift+`, `Ctrl+`)
  raise for such a window. Driving another process avoids both.
- **Keys:** `Alt+` is not there. A key that makes a character lands one step
  later in the program; between two keys to an own window, pump. Enter presses
  the default button of a dialog and does nothing in a window without one.
- **The focused control** carries `[focused]`; a key without a role goes there.
- **Ids of UI Automation** (`DESK.FIND` on such a window) belong to one read;
  an id of an older read raises. Act by role and name instead of keeping ids.
- **Long windows:** `SNAPSHOT$(win, 80)`, or `AREA$` around the spot.
- **Passwords** read as `*`. Take test credentials from the project's seed or
  config, pass them into `FILL`, never print them.
- **Not handled:** `Alt+` combinations, menus of Win32 programs, drag and
  drop, tooltips. Say so instead of working around it with pictures; a gesture
  with the real pointer is `jdbeyes`, a missing call is a ticket in project
  `jdbasic`.
