# ASSETLIB: a folder of 3D models with a manifest that can be searched

A project keeps its models in one folder: each model a `.glb` file, a
contact sheet beside it, and one `assets.json` that lists them with
their tags, their size, where they came from and under which licence.
ASSETLIB writes and reads that list and finds models in it by name and
by tag. The folder is an argument of every call, so the library can lie
anywhere, also outside the repository of the program.

The list and the search need nothing but files. `STORE` and `LOAD` go
through `SCENE.SAVE`, `SCENE.SHEET` and `SCENE.LOAD` and need a build
with OPENGL.

Stands in for: an asset index such as the `.blend` asset catalogs of
Blender, or a hand-kept `assets.json` with a `glob` over a folder.

## Quick start

```basic
IMPORT ASSETLIB

DIM folder$ = "my_assets"
DIM crate = SCENE.CREATE("mesh", {"name": "crate", "geometry": SCENE.CREATE("box"), "material": SCENE.CREATE("standard")})
DIM entry = ASSETLIB.STORE(folder$, "crate", crate, {"tags": ["prop", "wood"], "licence": "CC0-1.0"})
PRINT entry{"file"}, entry{"preview"}, entry{"bounds"}

DIM hits = ASSETLIB.SEARCH(folder$, "cra", ["wood"])
PRINT LEN(hits), hits[0]{"name"}
DIM copy_node = ASSETLIB.LOAD(folder$, "crate")
```

## The entry of a model

An entry is a map with these keys, always all of them:

| Key | Value |
|---|---|
| `"name"` | the name of the model: 1 to 64 characters out of `a-z`, `0-9`, `_` and `-`, the first a letter or a digit |
| `"file"` | the model file, a path below the folder with `/` between its parts; default `<name>.glb` |
| `"tags"` | an array of strings: lower case, without spaces around them, each once, in the order of the alphabet |
| `"bounds"` | the box around the model, `[minx, miny, minz, maxx, maxy, maxz]`, or `[]` when it is not known |
| `"preview"` | the picture of the model, a path below the folder, or `""` |
| `"origin"` | `"code"` (built by a program, the default), `"generated"` (made by a model from a prompt) or `"imported"` (taken from elsewhere) |
| `"prompt"` | the prompt a generated model was made with, or `""` |
| `"source"` | where an imported model came from (an address, a name), or `""` |
| `"licence"` | the licence as text, such as `"CC0-1.0"`; default `"unknown"` |
| `"added"` | the day the entry was first made, `YYYY-MM-DD` |

## API

| Call | Answers |
|---|---|
| `ASSETLIB.LIST(folder$)` | an array of all entries in the order of their names; `[]` for a folder without `assets.json` or one that is not there |
| `ASSETLIB.FIND(folder$, name$)` | the entry with that name, or `NONE` |
| `ASSETLIB.HAS(folder$, name$)` | `TRUE` when there is such an entry |
| `ASSETLIB.PUT(folder$, info)` | the entry as it was written. `info` is a map with at least `"name"`; a key it leaves out takes its default. An entry of that name is replaced, and keeps its `"added"` unless `info` gives one. Makes the folder and `assets.json` when they are not there |
| `ASSETLIB.DROP(folder$, name$)` | `TRUE` when an entry of that name was taken out of the list, `FALSE` when there was none. The files of the model stay |
| `ASSETLIB.SEARCH(folder$, [query$], [tags])` | an array of the entries that match, best first |
| `ASSETLIB.TAGS(folder$)` | a map from each tag to the number of entries that carry it |
| `ASSETLIB.PATH$(folder$, name$)` | the path of the model file: the folder, a `/`, and `"file"` |
| `ASSETLIB.STORE(folder$, name$, node, [info])` | the entry. Writes the node and everything below it as `<name>.glb` into the folder, a contact sheet as `<name>.png`, and puts the entry with `"bounds"` and `"preview"` filled in. `info` gives the other keys; `"cell"` in it is the size of one view of the sheet in pixels (default 128). Needs OPENGL |
| `ASSETLIB.LOAD(folder$, name$)` | the top node of a new copy of the model, from `SCENE.LOAD`. Needs OPENGL |

## Search

`query$` is split at spaces into words; upper and lower case are the
same. An entry matches when every word is part of its name or is one of
its tags, and when it carries every tag of the `tags` array. An empty
query with no tags matches every entry.

The order: for each word an entry gets 3 points when the word is its
whole name, 2 when its name begins with the word, 1 otherwise (the word
is inside the name, or is a tag). More points come first; entries with
the same points are in the order of their names.

## Errors

Every error is thrown with a text that begins with the name of the
call, such as `ASSETLIB.PUT: `. They are:

- a name that is not 1 to 64 characters out of `a-z`, `0-9`, `_`, `-`,
  or begins with `_` or `-`;
- `info` without `"name"`, in `PUT`;
- a `"file"` or `"preview"` that is absolute, has a `:` in it, a `..`
  as one of its parts, or begins with `/` or `\`;
- an `"origin"` other than the three;
- `"bounds"` that are neither empty nor six numbers;
- `"tags"` that is not an array of strings, or a tag that is empty or
  has a space or a comma in it;
- `"added"` that is not `YYYY-MM-DD`;
- an `assets.json` that is not JSON, has no `"assetlib": 1`, or holds
  an entry that breaks one of these rules; the text names the file;
- `PATH$` and `LOAD` for a name the list does not have;
- a key in `info` that an entry does not have (`"cell"` is known to
  `STORE` only);
- `STORE` and `LOAD` in a build without OPENGL.

A call that is refused leaves `assets.json` as it was. An error of
`SCENE.SAVE`, `SCENE.SHEET` or `SCENE.LOAD` inside `STORE` and `LOAD` comes
through with its own text, which begins with the name of that builtin;
the `.glb` of a store that failed at its sheet stays in the folder.

## The file

`assets.json` is JSON text with one model on each line, in the order of
the names, and the keys of an entry in the order of the table above, so
two versions of it compare line by line:

```
{"assetlib": 1, "assets": [
  {"name": "crate", "file": "crate.glb", "tags": ["prop", "wood"], "bounds": [-0.5, -0.5, -0.5, 0.5, 0.5, 0.5], "preview": "crate.png", "origin": "code", "prompt": "", "source": "", "licence": "CC0-1.0", "added": "2026-12-04"}
]}
```

Lines end with a line feed; each entry line begins with two spaces and
all but the last end with a comma. An empty list is written as
`{"assetlib": 1, "assets": [`, a line break and `]}`. The file ends
with a line break. Writing the list again without a change gives the
same bytes. A key in an entry that is not in the table is an error when
the file is read; a key an entry of the file leaves out, other than
`"name"`, takes its default.

## Notes

- Every call reads `assets.json` anew, and a call that changes the list
  writes the whole file. Two programs that change one folder at the same
  time are not kept apart.
- `DROP` leaves the `.glb` and the `.png` where they are; removing files
  is the caller's step.
- The box of `"bounds"` is the one `SCENE.DUMP` gives for the node: in
  the coordinates of the world the node was in when it was stored. A
  node without a mesh below it has `[]`; `STORE` writes its `.glb` but no
  sheet, and its `"preview"` is `""`.
- `STORE` writes the `.glb` first, the sheet second and the list last,
  so a failed store leaves the list as it was.
- Pictures a model uses are not copied; `SCENE.SAVE` names them by their
  place relative to the `.glb`. A model that is to move with the folder
  keeps its pictures beside or below it.
- A library of generated models belongs in a folder of its own, not in
  the repository of a public program.

## Files

- `lib/assetlib.jdb`: the module
- `tests/jdlibs/assetlib_selftest.jdb`: the self test
- `jdb/demos/jdlibs/assetlib_demo.jdb`: three models stored, searched and loaded again
