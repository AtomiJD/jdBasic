---
name: jdbweb
description: Test and inspect a web application as text instead of screenshots - lib/cdp.jdb drives Chrome or Edge over the DevTools protocol and returns the page as one line per control (role, name, value, state, colors, box). Use whenever a web page or browser-based app has to be checked, clicked through, filled in or verified (a customer web app, jdTrakr, shopme, printme, any HTML a jdBasic server renders), before reaching for a screenshot or browser automation by picture. Runs headless, never touches the real mouse or keyboard.
---

# jdbweb - a web page as text

A screenshot costs a round per step and the text in it is read approximately.
`lib/cdp.jdb` (module `CDP`, page `lib/cdp_lib_readme.md`) gives the page as
exact text in a few milliseconds and acts on it by role and name. So the rule:

**Write the whole check as one jdBasic program. Read text. Take a picture only
when a check failed and the text does not explain why.**

## The loop

1. **Look once.** Print `CDP.SNAPSHOT$(page)` to learn the roles and names.
2. **Write the test** as one program: act, wait, compare, print PASS or FAIL
   per check.
3. **Run it once.** Read only its output.
4. **On FAIL:** print `CDP.SNAPSHOT$` or `CDP.AREA$` of the spot; `CDP.SHOT`
   of one element only if the text is not enough, then `Read` the PNG.

## Skeleton

```basic
IMPORT CDP

DIM page AS MAP = CDP.LAUNCH("http://127.0.0.1:8080/")
DIM failed AS INTEGER = 0
TRY
    CDP.FILL(page, "textbox", "Customer", "ACME Ltd")
    CDP.CHOOSE(page, "combobox", "Country", "Austria")
    CDP.CLICK(page, "button", "Save order")
    IF NOT CDP.WAIT_TEXT(page, "Saved for ACME Ltd", 5000) THEN
        failed = failed + 1
        PRINT "FAIL save: "; CDP.SNAPSHOT$(page, "#status")
    ENDIF
    IF CDP.STYLE$(page, "#status", "background-color") <> "rgb(0, 255, 65)" THEN
        failed = failed + 1
        PRINT "FAIL color: "; CDP.AREA$(page, 0, 300, 1280, 80)
    ENDIF
CATCH
    failed = failed + 1
    PRINT "ERROR: "; ERRMSG$
    PRINT CDP.SNAPSHOT$(page, "", 60)
ENDTRY
CDP.QUIT(page)
PRINT IIF(failed = 0, "PASS", "FAILED " + STR$(failed))
```

`CDP.QUIT` must run on every path: a program that ends without it leaves a
headless browser and its profile folder behind. Keep it after `ENDTRY`, and
put no `END` or `THROW` between `LAUNCH` and it.

## What to call

| Need | Call |
|---|---|
| the page, or the part under an element | `SNAPSHOT$(page, [selector$], [limit])` |
| a rectangle of the window, with colors and boxes | `AREA$(page, x, y, w, h)` |
| the element at a point | `AT$(page, x, y)` |
| text / a computed style of one element | `INNER$`, `STYLE$` |
| anything else from the page | `JS(page, expr$)` |
| act by role and name | `CLICK`, `FILL`, `CHOOSE`, `KEY` |
| act by CSS selector | `CLICK_CSS`, `FILL_CSS`, `CHOOSE_CSS` |
| wait for the page, never `SLEEP` | `WAIT_TEXT`, `WAIT_JS` |
| a picture, last resort | `SHOT(page, path$, [selector$])` |

A control without a name shows `css=<selector>` on its line: use that selector
with the `_CSS` calls. Two controls with the same role and name: `CLICK` takes
the first, reach the other by selector.

## Exploring live through the MCP

On the jdBasic MCP the browser stays open between `jdb_eval` calls, so a page
can be explored step by step, each step a few milliseconds:

```basic
IMPORT CDP
DIM page AS MAP = CDP.LAUNCH("http://127.0.0.1:8080/")   ' first call
PRINT CDP.SNAPSHOT$(page, "", 80)                         ' any later call
```

End with `CDP.QUIT(page)` in the same session. Use this to find names and
selectors, then put the finished steps into one program.

## Traps

- **`IMPORT CDP` cannot load:** the runtime is older than the module. Run with
  `JDBASIC_PATH=<repo>/lib`, or use `build_test/jdBasic.exe` from the repo root.
- **Login:** take test credentials from the project's seed or config, pass them
  into `FILL`, never print them. A password field reads as dots in the text.
- **Limit long pages:** `SNAPSHOT$(page, "#main", 80)`; a full application page
  can be hundreds of lines.
- **A click lands on what covers the control:** dismiss a cookie banner first.
- **Not handled:** iframes, a second tab, downloads, browser dialogs. Say so
  instead of working around it with pictures; it is a ticket in project
  `jdbasic`.
- **Not a web page?** A native Windows window is `jdbdesk`; GFX, GL or TUI
  output is `jdbeyes`.
