# The web page: parts and how they meet

`index.html` holds the markup, `css/` the looks, `js/` the scripts. Plain
scripts, no build step, no CDN, no framework. Every script after `js/ide.js`
wraps itself in a function and adds at most one name to `window`.

## The core: `ide` (`js/ide.js`)

| Member | Meaning |
|---|---|
| `ide.on(name, fn)`, `ide.emit(name, data)` | events, see below |
| `ide.beforeStart` | list of functions run once when the runtime is ready and before `?prog=` starts; each may be async; one that answers `false` keeps the program from starting |
| `ide.fs` | the runtime's file system (Emscripten `FS`), `null` before `ready` |
| `ide.module`, `ide.term`, `ide.editor` | runtime, xterm, Monaco editor |
| `ide.program`, `ide.setProgram(src, path)` | the program that Run starts; `path` sets the folder it runs in |
| `ide.runCode(code, dir, keep = false)` | runs code, resolves at its end; refused while one runs. Starts clean; with `keep` the variables of the last run stay, as at the prompt |
| `ide.cwd` | the folder of the prompt |
| `ide.check(src, dir)` | `[{message, line, file}]` without running anything, one error at most; `[]` while a program runs |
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
- `/guest`: a program from a link runs here. In guest mode the visitor's files
  are never loaded, so no shared program can read, change or send them.
  Its network calls carry no cookies (`jdbGuest` tells the runtime).
  Guest mode is decided before any file of the visitor is read.

## Links

`#p=1.<data>` carries a program: raw deflate, then base64url, of the JSON
`{"t": title, "a": author, "m": main file, "f": {name: text}}`. The fragment is
never sent to a server. A file in `f` that is no UTF-8 text stands there as `{"b": base64}`. `?prog=<address>` loads a program from elsewhere.
A shared program waits on the start card until the visitor presses Play.

## The help data (`wasm/help/`, made by `tools/gen_web_help.jdb`)

`help/index.json`: `{"sections": [{"id", "title", "level", "parent"}],
"names": {"SPRITE.CREATE": {"id": section, "sig": text, "text": first
sentence}}, "keywords": [...]}`. `help/s/<id>.html`: one section, with the
heading ids the index of `doc/languages.md` links to. A section may also have `page` (the file that holds the
heading) and `off` (why it does not apply in the browser), a name may have
`off`. `help/text.json` is the full text, loaded by the first search.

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
