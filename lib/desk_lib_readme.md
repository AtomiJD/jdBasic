# DESK: a native Windows window read and driven as text

`lib/desk.jdb` hands a window back as text: one line per control with
its role, name, value and state. A test fills fields, clicks controls by
role and name, picks list items, waits for the window to change and
compares text. A screenshot is taken only when a check fails.

It talks to the controls with window messages through `DECLARE FUNC`,
so the real cursor stays where it is, the window needs no focus, and a
test runs while the machine is in use. It reads windows made of Win32
controls: `FORM.*` programs, VB6 programs, classic dialogs, message
boxes. Windows only. The lines and the calls match
[CDP](cdp_lib_readme.md), which does the same for a web page.

Stands in for: pywinauto, pyautogui.

## Quick start

```basic
IMPORT DESK

DIM win AS INTEGER = DESK.WINDOW("Task List", 5000)
PRINT DESK.SNAPSHOT$(win)

DESK.FILL(win, "textbox", "Task", "Buy milk")
DESK.CLICK(win, "button", "Add")
IF DESK.WAIT_TEXT(win, "item " + CHR$(34) + "Buy milk") THEN
    PRINT "PASS"
ELSE
    DESK.SHOT(win, "failed.png")
ENDIF
```

What `SNAPSHOT$` prints:

```
window "Task List"
  textbox "Task" value="Buy milk"
  button "Add"
  button "Cancel" [disabled]
  list ""
    item "Port VB6 forms"
    item "Ship P1" [selected]
  checkbox "Show done" [checked]
  combobox "Kind" value="feature"
    item "bug"
    item "feature" [selected]
  text "Nothing yet"
```

## API

### Finding

| Call | What it answers |
|------|-----------------|
| `WINDOW(title_part$, [timeout_ms], [class$], [pid])` | The handle of the first visible window whose title holds the text, waited for up to `timeout_ms`; `0` when none appears. `class$` narrows it to one window class, `"#32770"` for a dialog or a message box; `pid` to the windows of one process. |
| `WINDOWS$([pid])` | The visible windows of the desktop, one line each: handle, class, title. With `pid` only those of that process. |
| `PROCESS(win)` | The id of the process the window belongs to, `0` when the window is gone. With it a test stays inside the program it started: `DESK.WINDOW("Save", 5000, "#32770", DESK.PROCESS(win))`. |
| `FIND(win, role$, [name$], [nth])` | The handle of the control with this role and name, `0` when there is none; for an element read through UI Automation its id of that read. An empty name takes any control of the role, `nth` the nth match. |
| `SOURCE(mode$)` | Where the controls are read from: `"messages"`, `"uia"` or `"auto"` (the start value). See UI Automation below. |

### Reading

| Call | What it answers |
|------|-----------------|
| `SNAPSHOT$(win, [limit])` | The window as text, indented by depth. `limit` (default 400) is the number of lines, the rest is counted in a last line. |
| `AREA$(win, x, y, w, h, [limit])` | The controls of the window that touch a rectangle of the screen, each line with `box=x,y,width,height`. For an area around a point, pass `x - r, y - r, 2 * r, 2 * r`. |
| `AT$(x, y)` | The control at a point of the screen as one line with its box and `px=` the color of the pixel there. |
| `VALUE$(win, role$, [name$], [nth])` | What a control holds: the text of a field or a combobox, the caption of anything else. |

### Acting

| Call | What it does |
|------|--------------|
| `CLICK(win, role$, [name$], [nth])` | Clicks the control. A button is pressed and a checkbox changes through their own message; anything else gets a mouse click in its middle. The call returns at once. |
| `FILL(win, role$, name$, text$, [nth])` | Replaces what a text field holds. |
| `CHOOSE(win, role$, name$, item$, [nth])` | Picks the item of a list or a combobox by its text. |
| `KEY(win, key$, [role$], [name$], [nth])` | Presses a key: `"Enter"`, `"Tab"`, `"Escape"`, `"Space"`, `"Backspace"`, `"Delete"`, `"Insert"`, `"Home"`, `"End"`, `"PageUp"`, `"PageDown"`, `"Left"`, `"Up"`, `"Right"`, `"Down"`, `"F1"` to `"F12"`, a letter or a digit. `"Shift+"` and `"Ctrl+"` before it hold those keys: `"Shift+Tab"`, `"Ctrl+S"`. Without a role the key goes to the control that has the keyboard focus, with one to that control. |
| `TYPE_TEXT(win, text$, [role$], [name$], [nth])` | Types a text character by character at the caret, as the keyboard would; a line end is the Enter key. `FILL` replaces what a field holds, `TYPE_TEXT` adds to it and lets the program react to each character. |
| `DISMISS(win)` | Asks the window to close, as its close button does. |

### Waiting and pictures

| Call | What it does |
|------|--------------|
| `WAIT_TEXT(win, text$, [timeout_ms])` | Waits until the text of the window, as `SNAPSHOT$` gives it, holds `text$`. `FALSE` when the time (default 5000) runs out or the window is gone. |
| `WAIT_GONE(win, [timeout_ms])` | Waits until the window is closed. |
| `SHOT(win, path$)` | A picture of the window. |

### Underneath

| Call | What it does |
|------|--------------|
| `ROLE$(class$, style)` | The role of a control from its window class and style bits. |
| `LABEL$(caption$)` | A caption as a name: the `&` of the access key and a closing colon go. |
| `LINE$(role$, name$, value$, states$, [box])` | One line as `SNAPSHOT$` writes it. |

A call that cannot do its job raises: no control with that role and
name, a disabled control, an item that is not in the list, a window
that is gone, a window that does not answer within three seconds.

## Notes

- **Roles:** `button`, `checkbox`, `radio`, `group`, `textbox`, `text`,
  `list`, `combobox`, `item`, `dialog`, `window`. A control of another
  window class shows under its class name in lower case, for example
  `systabcontrol32`.
- **Names:** a button, a checkbox and a text are named by their caption.
  A field, a list or a combobox takes the text right before it in the
  window as its name, the way a label stands before its field, and that
  text gets no line of its own. Without one the name is empty: use
  `nth`.
- **States** stand in brackets: `checked`, `unchecked`, `disabled`,
  `readonly`, `selected`, `focused` (the control with the keyboard focus).
- **Passwords:** a password field shows as many `*` as it holds
  characters, and `AT$` shows no value for one.
- **Lists** show their first 50 items, then a line with the count of the
  rest.
- **What it does not see:** a window that draws its own controls shows
  as one line or as nothing: browsers and programs built on them, and
  `SCREEN`, `GL` and ImGui windows. A browser page is read with CDP.
- **UI Automation:** on a build with the `UIA` flag (`OS.FEATURE("UIA")`)
  the module can read a window through the `UIA.*` builtins instead:
  programs that draw their own controls and publish them to screen
  readers. `SOURCE("uia")` reads every window that way, `"messages"`
  never, and `"auto"` uses it for a window in which messages find a
  surface they cannot look into. The lines are the same, with more roles (`menuitem`,
  `tabitem`, `treeitem`, `cell`, ...) and more states (`expanded`,
  `collapsed`, `focused`, `offscreen`); a label keeps its own line. The
  line of the window says `hidden`, `minimized` or `cloaked` when the
  window is in that state (this source only; a hidden window answers
  little more than its frame).
  Reading takes tens of milliseconds, not one. `CLICK`, `FILL` and
  `CHOOSE` act through UI Automation on such a window. `AREA$` works,
  `AT$` stays with messages.
- **Office through UI Automation:** an Access form gives its text
  boxes, check boxes and buttons; a text box is named by its section and
  control name ("Detail Section, txtCustomer" in the language of the
  installation), not by the label before it. `FILL` writes into the
  edit window Access lays over the field once it has the focus. Event
  code of a database that is not trusted does not run, whoever clicks.
  Excel gives its cells as `cell "B2" value="..."`; `CLICK` on a cell
  selects it. Write a cell through COM (`Range("B2").Value`): setting
  it through UI Automation answers done and changes nothing, and
  `UIA.ACT(id, "invoke")` on a cell starts editing it, after which
  Excel refuses COM calls until the edit ends; `KEY(win, "Escape")` ends it.
  A form of VBA (a UserForm) reads through UI Automation with its text
  boxes, labels and buttons, and `FILL` sets a text box. Pressing or
  focusing one of its controls through UI Automation makes Office fail
  in its forms library, so `CLICK`, and `KEY` or `TYPE_TEXT` with a
  role, raise on such a form: and so does `CHOOSE`, and `FILL` on a control that takes no text; press `KEY(form, "Enter")` or
  `KEY(form, "Escape")` without a role. A program that started Excel
  through COM calls `RELEASEALL` after `Quit`; Excel stays in memory as
  long as the program holds one of its objects.
- **Keys and typed text are posted** as messages, so the real keyboard
  is not used and the window needs no focus on the desktop. A key that
  makes a character (Backspace, Space, Enter, a letter) does so one step
  later in the program; `KEY` pauses 30 ms for a window of another
  program, and a test that drives a window of its own lets it work
  between two keys. Held keys (`Shift+`, `Ctrl+`) work for a window of
  another program only, `Alt+` not at all. A key does what the program
  makes of it: Enter presses the default button of a dialog, and
  nothing in a window that has none.
- **A click is posted**, so `CLICK` returns before the program has
  reacted, also when it answers with a message box. Wait for the result
  with `WAIT_TEXT`, and for a dialog with
  `DESK.WINDOW(title$, 5000, "#32770")`.
- **A window of the same program:** a test can open a `FORM.*` window
  and drive it in one program. It then has to let the window work on
  its messages itself, with `FORM.DOEVENTS()` in its own wait loop;
  `WAIT_TEXT` does not do that.
- **Boxes and points** are in screen pixels.
- **Texts** travel as UTF-16 and come back as UTF-8, up to 32000
  characters per control.

## Speed

A window with ten controls, one run each:

| Step | Interpreted |
|------|-------------|
| `SNAPSHOT$` | 1.4 ms |
| `FILL`, `CLICK` and `WAIT_TEXT` on a window of another process | 13.5 ms |
| the self test with the window, 63 assertions | 0.3 s |

## Files

- `lib/desk.jdb`: the module
- `tests/jdlibs/desk_selftest.jdb`: the self test; roles, names and
  lines always, the part with a real window with `JDB_DESK_LIVE=1` on a
  build with the `FORMS` flag
- `jdb/demos/jdlibs/desk_demo.jdb`: a small form opened, filled and checked
