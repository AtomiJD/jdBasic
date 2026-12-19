# CDP: a web page read and driven as text

`lib/cdp.jdb` starts Chrome or Edge, opens a page and hands it back as
text: one line per control with its role, name, value and state, taken
from the browser's accessibility tree. A test fills fields, clicks
controls by role and name, waits for the page to change and compares
text and colors. A screenshot is taken only when a check fails. The
browser runs without a window, and clicks and keys go to the page, not
to the real mouse and keyboard, so a test runs while the machine is in
use.

It speaks the DevTools protocol over a WebSocket client written on
`NET.*`, and needs nothing installed beside the browser.

Stands in for: playwright, selenium, pyppeteer.

## Quick start

```basic
IMPORT CDP

DIM page AS MAP = CDP.LAUNCH("http://127.0.0.1:8080/")
PRINT CDP.SNAPSHOT$(page)

CDP.FILL(page, "textbox", "Customer", "ACME Ltd")
CDP.CLICK(page, "button", "Save order")
IF CDP.WAIT_TEXT(page, "Saved for ACME Ltd") THEN
    PRINT "PASS "; CDP.STYLE$(page, "#status", "background-color")
ELSE
    CDP.SHOT(page, "failed.png", "#status")
ENDIF
CDP.QUIT(page)
```

What `SNAPSHOT$` prints for a small form:

```
RootWebArea "Order desk"
  heading "Order form"
  form ""
    textbox "Customer" value="ACME Ltd"
    checkbox "Express delivery" [checked]
    combobox "Country" value="Germany" [collapsed]
      option "Austria"
      option "Germany" [selected]
    button "Save order"
    button "Cancel" [disabled]
  status "Not saved"
```

## API

### Browser

| Call | What it does |
|------|--------------|
| `LAUNCH([url$], [opts])` | Starts a browser with a profile folder of its own and opens `url$`. Answers the connection map every other call takes. `opts`: `"browser"` (path), `"headless"` (default `TRUE`), `"width"`, `"height"`. |
| `ATTACH(port)` | Connects to a browser that was started with `--remote-debugging-port`. |
| `NAVIGATE(conn, url$, [timeout_ms])` | Opens another address and waits until the page has loaded. |
| `QUIT(conn)` | Ends a browser `LAUNCH` started and removes its profile folder; after `ATTACH` it only closes the connection. |
| `BROWSER$()` | The Chrome or Edge found on this machine, or `""`. The variable `JDB_BROWSER` names another one. |

### Reading

| Call | What it answers |
|------|-----------------|
| `SNAPSHOT$(conn, [selector$], [limit])` | The page as text, in document order, indented by depth. With a CSS selector only the part under that element; `limit` (default 400) is the number of lines, the rest is counted in a last line. |
| `AREA$(conn, x, y, w, h, [limit])` | The part of the page inside a rectangle of the window, as `SNAPSHOT$` writes it, each line with `fg=` the text color, `bg=` the background where the element has one, and `box=x,y,width,height`. For an area around a point, pass `x - r, y - r, 2 * r, 2 * r`. |
| `AT$(conn, x, y)` | The element at a point as one line: tag and id, text, text color, the background behind it, and its box. |
| `INNER$(conn, selector$)` | The visible text of an element. |
| `STYLE$(conn, selector$, prop$)` | A computed style, for example `"background-color"`. |
| `FIND(conn, role$, [name$])` | The DOM node id of the first control with this role and name, `0` when there is none. |
| `JS(conn, expr$)` | The value of a JavaScript expression in the page. A promise is awaited, `undefined` answers `NONE`. |

### Acting

| Call | What it does |
|------|--------------|
| `CLICK(conn, role$, [name$])` | Clicks the control with this role and name. It is scrolled into view first. |
| `CLICK_CSS(conn, selector$)` | The same for the element a CSS selector names. |
| `CLICK_AT(conn, x, y)` | A click at a point of the page. |
| `FILL(conn, role$, name$, text$)` | Replaces what a text field holds, as typing would. |
| `FILL_CSS(conn, selector$, text$)` | The same by selector. |
| `CHOOSE(conn, role$, name$, option$)` | Picks the option of a select by its text or its value; the page gets the `input` and `change` events of a user's pick. |
| `CHOOSE_CSS(conn, selector$, option$)` | The same by selector. |
| `KEY(conn, key$)` | One key: `Enter`, `Tab`, `Escape`, `Backspace`, `Delete` and the four arrow keys. |

### Waiting and pictures

| Call | What it does |
|------|--------------|
| `WAIT_TEXT(conn, text$, [timeout_ms])` | Waits until the page shows the text. `FALSE` when the time (default 5000) runs out. |
| `WAIT_JS(conn, expr$, [timeout_ms])` | Waits until the expression is true in the page. |
| `SHOT(conn, path$, [selector$])` | A PNG of the page, or of one element. |

### Underneath

| Call | What it does |
|------|--------------|
| `CMD(conn, method$, [params])` | Any command of the DevTools protocol, for example `CDP.CMD(page, "Page.reload", 0)`. Answers its result map. |
| `RENDER$(nodes, [root_backend], [limit], [hints], [only])` | The text `SNAPSHOT$` makes, from the nodes of `Accessibility.getFullAXTree`. `hints` maps a DOM node id to a text added to its line; with `only`, a map of DOM node ids, the other nodes get no line. |
| `FRAME$(text$)` | The bytes of one WebSocket text frame. |
| `UNFRAME(buffer$)` | The first frame in a buffer as a map: `complete`, `fin`, `opcode`, `text`, `used`. |

A call that cannot do its job raises: no control with that role and
name, a selector that matches nothing, an exception in the page, an
error of the browser, a browser that stops answering.

## Notes

- **Roles and names** are the ones the browser gives to screen readers:
  `button`, `textbox`, `checkbox`, `link`, `combobox`, `heading`. The
  name of a field is its label. A page whose controls carry no labels
  reads poorly here for the same reason it reads poorly there; use the
  `_CSS` calls for it.
- **A control without a name** gets a selector at the end of its line,
  `textbox "" css=input[name="password"]`: its id, its name, or the
  way down to it from the nearest element with an id, whichever names
  that one element and no other. It is ready for the `_CSS` calls and
  costs two protocol calls per such control.
- **States** stand in brackets: `checked`, `unchecked`, `disabled`,
  `expanded`, `collapsed`, `selected`, `required`, `focused`, `pressed`,
  `readonly`, and `invalid=...` when a field is.
- **What is left out:** text a control already carries as its name, the
  text of a label, and boxes without a role. A control without a name
  takes the text under it.
- **Passwords:** the browser hands a password field out as dots, and
  `AT$` shows no value for one.
- **Two controls with the same role and name:** `CLICK`, `FILL`,
  `CHOOSE` and `FIND` take the first one in the page. Reach the others
  with the `_CSS` calls.
- **A click** goes to the middle of the control's box. What lies over
  it there, a cookie banner or a dialog, gets the click.
- **An area** is measured in the window as it is scrolled, like `AT$`
  and `CLICK_AT`. An element counts when its box touches the rectangle,
  so a container that spans the area has a line too. `AREA$` reads
  the layout of the whole page in one call (about 10 ms on a small
  page) and does not add selectors for controls without a name.
- **`WAIT_JS`** counts an expression that raises as not yet true, so
  `document.querySelector('#x').value === 'a'` can wait for `#x` to
  appear. A typing error in the expression therefore ends as a timeout.
- **Waiting** polls every 25 ms. `NAVIGATE` waits for the document to
  finish loading, not for requests the page makes afterwards; wait for
  what the page shows with `WAIT_TEXT`.
- **One page:** the connection is to the first tab. Frames inside the
  page, more tabs, file downloads and dialogs of the browser are not
  handled.
- **Events** of the protocol are read and dropped.
- **The WebSocket client** connects to `127.0.0.1` only, without TLS,
  and sends its frames with a mask key of zero. That is enough for a
  browser on the same machine and not meant for anything else.
- **A profile folder** is made in the temp directory for every
  `LAUNCH`, so a test never sees the cookies or the extensions of the
  browser the user works in. `QUIT` removes it. A program that ends
  without `QUIT`, because a check raised, leaves the browser running
  and the folder behind: put the test between `TRY` and `FINALLY`
  and call `CDP.QUIT` in the `FINALLY` part.

## Speed

Chrome on Windows, one run each, a local page with a form of six
controls:

| Step | Interpreted |
|------|-------------|
| `LAUNCH`, browser up and page loaded | 310 ms |
| `SNAPSHOT$` | 2.5 ms |
| `FILL`, two `CLICK`s and `WAIT_TEXT` on a page that answers after 200 ms | 300 ms |
| `AREA$` of the top of the page, 12 lines | 11 ms |
| the self test with the live part, 88 assertions | 1.1 s |
| the self test without a browser, 43 assertions | 6 ms |
| a kanban web application with a login: sign in, fill and send a form, read the board back (74 lines) | 1.4 s |

Compiled, the same steps take the same time: the browser is what is
waited for.

## Files

- `lib/cdp.jdb`: the module
- `tests/jdlibs/cdp_selftest.jdb`: the self test; the frames and the
  saved tree always, the part with a real browser with `JDB_CDP_LIVE=1`
- `tests/jdlibs/fixtures/cdp_page.html`, `cdp_axtree.json`: the page the
  test drives and its saved accessibility tree
- `jdb/demos/jdlibs/cdp_demo.jdb`: a sign-up form filled, sent and checked
