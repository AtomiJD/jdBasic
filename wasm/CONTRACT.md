# The web page: parts and how they meet

`index.html` holds the markup, `css/` the looks, `js/` the scripts. Plain
scripts, no build step, no CDN, no framework. Every script after `js/ide.js`
wraps itself in a function and adds at most one name to `window`.

## The core: `ide` (`js/ide.js`)

| Member | Meaning |
|---|---|
| `ide.on(name, fn)`, `ide.emit(name, data)` | events, see below |
| `ide.beforeStart` | list of functions run once when the runtime is ready and before `?prog=` starts; each may be async; one that answers `false` keeps the program from starting |
| `ide.beforeRun` | list of functions called with `{code, dir}` before a program starts (not before a line of the prompt); each may be async; one that answers `false` keeps the program from starting |
| `ide.fs` | the runtime's file system (Emscripten `FS`), `null` before `ready` |
| `ide.module`, `ide.term`, `ide.editor` | runtime, xterm, Monaco editor |
| `ide.program`, `ide.setProgram(src, path)` | the program that Run starts; `path` sets the folder it runs in |
| `ide.runCode(code, dir, keep = false)` | runs code, resolves at its end; refused while one runs. Starts clean; with `keep` the variables of the last run stay, as at the prompt |
| `ide.cwd` | the folder of the prompt |
| `ide.check(src, dir)` | `[{message, line, file}]` without running anything, one error at most; `[]` while a program runs |
| `ide.textLines(src)` | a map from line (from 1) to `'head'`, `'text'` or `'end'` for the lines of the `TEXT ... ENDTEXT` blocks; the `'text'` lines are a string, no code |
| `ide.running` | a program runs |
| `ide.stop()` | ends the running program; the promise resolves when it has ended |

| Event | Data |
|---|---|
| `ready` | the runtime is up and `ide.fs` works |
| `editor-ready` | `{editor, monaco}` |
| `program` | `{src, path}`: another program was set |
| `run-start`, `run-end` | `{code, dir}`, `{}` |
| `run-error` | `{message, line, file}`; `line` counts from 1 (lane A) |
| `gfx-open`, `gfx-close` | the canvas shows or goes |
| `document` | `{path, edited}`: which file the editor shows and whether it has changes that are not saved |
| `before-run` | `{code}`: a program of the address starts in a moment (lane A) |
| `layout`, `gallery` | the panels moved; the gallery opened or closed |
| `files` | `{path}`: a user file was written, renamed or removed (lane B) |

## Folders in the runtime's file system

- `/home/user`: the files of the visitor, kept in IndexedDB. Nothing else is kept.
- `/lessons`, `/music`, `/tools` and the programs at `/`: part of the build.
- `/bunnies`: the game Three Bunnies, a pack (`js/packs.js`). It is not part of
  the build: `packs/bunnies.pack` is loaded when the game starts, and in the
  background when an editor starts, whose Open lists the files of the game.
- `/guest`: a program from a link runs here. In guest mode the visitor's files
  are never loaded, so no shared program can read, change or send them.
  Its network calls carry no cookies (`jdbGuest` tells the runtime).
  Guest mode is decided before any file of the visitor is read.

## Links

`#p=1.<data>` carries a program: raw deflate, then base64url, of the JSON
`{"t": title, "a": author, "m": main file, "f": {name: text}}`. The fragment is
never sent to a server. A file in `f` that is no UTF-8 text stands there as `{"b": base64}`. `?prog=<address>` loads a program from elsewhere.
A shared program waits on the start card until the visitor presses Play.

## Tile sets

A tile set is a PNG and, beside it under the same name, a JSON file (optional;
a PNG alone works as before). The ready ones are `/tools/outdoor.png` and
`/tools/indoor.png`, 16 x 16 pixels a tile, 16 tiles in a row. Tiles count from 1.

```json
{"format": "jdbasic-tileset", "tile_w": 16, "tile_h": 16,
 "groups":   [{"name": "Ground", "first": 1, "count": 16}],
 "terrains": [{"name": "Water", "first": 49, "outside": 1, "solid": true}],
 "random":   [{"name": "Meadow", "tiles": [1, 2, 3], "weights": [8, 1, 1]}],
 "stamps":   [{"name": "Oak", "cols": 2, "rows": 3, "tiles": [0, 5, 21, 22, 37, 38], "solid": [0, 0, 0, 0, 1, 1]}],
 "anims":    [{"tiles": [200, 201, 202], "fps": 4}],
 "solid":    [65, 66]}
```

- A terrain is 47 tiles in a row from `first`, one for each set of like
  neighbours. The neighbours give the bits N 1, NE 2, E 4, SE 8, S 16, SW 32,
  W 64, NW 128; a corner counts only when both sides beside it are set. The 47
  masks this leaves, in ascending order, are the tiles (mask 0 first, 255 last).
  Beyond the edge of the map counts as like. `outside` is the tile the terrain
  borders on, 0 when its edges are transparent and it belongs on an upper layer.
- `anims`: a map cell holding the first tile of a list shows the others in turn.
  A terrain animates by a list for each of its tiles.
- `solid`: every tile a figure cannot walk through, those of terrains included.

## The help data (`wasm/help/`, made by `tools/gen_web_help.jdb`)

`help/index.json`: `{"sections": [{"id", "title", "level", "parent"}],
"names": {"SPRITE.CREATE": {"id": section, "sig": text, "text": first
sentence}}, "keywords": [...]}`. `help/s/<id>.html`: one section, with the
heading ids the index of `doc/languages.md` links to. A section may also have `page` (the file that holds the
heading) and `off` (why it does not apply in the browser), a name may have
`off`. `help/text.json` is the full text, loaded by the first search. The
guide `doc/guides/web-tools.md` comes first; its ids begin with `web-`, its
pictures are in `help/img/`.

A program shows a section by writing its id to `/help_request.txt`. The address
`?help=<id>` opens the page with that section.

## Who owns which file

| Lane | Files |
|---|---|
| A runtime | `src/*.cpp`, `build_wasm.sh`, `js/ide.js` |
| B files and links | `js/store.js`, `js/files.js`, `js/share.js`, `css/files.css`, `css/share.css` |
| C page and help | `index.html`, `css/ide.css`, `js/layout.js`, `js/complete.js`, `js/help.js`, `js/gallery.js`, `js/touch.js`, `css/*` of these, `tools/gen_web_help.jdb`, `help/`, `gallery/` |
| D tools | `programs/tools/*.jdb`, `programs/examples/*.jdb` |

A change in a file of another lane goes to that lane as a request.
Scripts add these names to the page: `store`, `files`, `share`, `layout`,
`help`, `gallery`, `touch`. `js/store.js` comes first of all scripts that add to
`ide.beforeStart`, since it answers `false` in guest mode.

`index.html` offers these places: `#files-slot`, `#toolbar-slot`, `#help-slot`,
`#card-slot`.
