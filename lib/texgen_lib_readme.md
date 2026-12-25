# TEXGEN: textures and sprites from a prompt, each paid for once

TEXGEN asks the OpenAI image API for a picture and turns it into what a
material needs: a tile without a seam with its normal map and roughness
map, a sprite with a transparent background, or the picture as it is.
Every picture lies in a cache under a hash of its request, so the same
prompt costs nothing the second time. Before each request a budget is
checked, and each result becomes an entry of an [ASSETLIB](assetlib_lib_readme.md)
folder with its prompt and its model. The request goes through REQ; the
maps of a surface are made by `SCENE.PICTURE`.

Stands in for: the openai SDK (`images.generate`) with a hand-made cache.

## Quick start

```basic
IMPORT TEXGEN

DIM gen = TEXGEN.NEW("my_assets", {"style": "Natural materials, muted colours.", "budget": 2})
DIM rock = TEXGEN.SURFACE(gen, "rock", "Weathered grey granite with thin cracks.")
DIM stone = SCENE.CREATE("standard", rock{"material"})
SCENE.SET(stone, "triplanar", 0.5)
PRINT rock{"cached"}, rock{"usd"}, TEXGEN.SPENT(gen){"left"}
```

The key is read from the environment variable `OPENAI_API_KEY` when a
request is made. It is no option, and it is in no answer, error or file.

## API

| Call | Answers |
|---|---|
| `TEXGEN.NEW(folder$, [options])` | a map that the other calls take. Makes the folder and its cache when they are not there |
| `TEXGEN.SURFACE(gen, name$, prompt$, [options])` | a result: `<name>.png` that repeats without a seam, `<name>_normal.png` and `<name>_roughness.png`. Needs OPENGL |
| `TEXGEN.SPRITE(gen, name$, prompt$, [options])` | a result: `<name>.png` with a transparent background |
| `TEXGEN.PICTURE(gen, name$, prompt$, [options])` | a result: `<name>.png` as it was made |
| `TEXGEN.PLAN(gen, kind$, prompt$, [options])` | what a call would do, without a request: `"prompt"` (the whole text), `"key"` (the hash), `"file"` (its place in the cache), `"cached"`, `"usd"` (the most it is expected to cost) and `"request"`. `kind$` is `"surface"`, `"sprite"` or `"picture"` |
| `TEXGEN.SPENT(gen)` | `"total"`, `"today"` and `"left"` in US dollars, from the ledger |

A result is a map: `"file"`, `"material"` (options for `SCENE.CREATE`,
with `"map"` and what else there is), `"cached"`, `"usd"` (what this call
cost), `"prompt"` and `"entry"` (the ASSETLIB entry).

### Options of NEW

| Key | Value |
|---|---|
| `"style"` | text that goes before each prompt: palette, technique, light |
| `"model"` | default `"gpt-image-2.6-flare"` |
| `"quality"` | `"low"`, `"medium"` (default), `"high"`, `"xhigh"` or `"max"` |
| `"size"` | `"1024x1024"` (default), `"1536x1024"` or `"1024x1536"` |
| `"budget"` | dollars the ledger may hold in all, default 5 |
| `"daybudget"` | dollars for one day, default 2 |
| `"price"` | dollars for one picture; needed for a model TEXGEN does not know |
| `"cache"` | the folder of the cache, default `<folder>/cache` |
| `"ledger"` | the file of the ledger, default `ledger.jsonl` in the cache; the budgets count what is in it. Projects that share a cache can each have their own |
| `"timeout"` | seconds to wait for a picture, default 180 |
| `"base"` | the address of the API, `https://` or `http://127.0.0.1:` |

### Options of a picture

`"quality"` and `"size"` as above, `"tags"` (an array, added to the kind)
and `"licence"` for the entry. `SURFACE` also takes `"pixels"` (width and
height of its files, 16 to 4096; the size of the picture when not given)
and, for `SCENE.PICTURE`, `"blend"` (0.25), `"strength"` (1) of the normal
map, `"low"` (0.4) and `"high"` (1) of the roughness.

An unknown option is an error, before anything is paid.

## Money

- The ledger is a text file, `ledger.jsonl` in the cache, one line for each booking.
  The estimate is booked before the request, and the difference to the
  tokens the API reports after it.
- A picture that would go over a budget is an error and no request.
- No request is repeated. When no answer comes, the server fails or the
  prompt is not allowed, the estimate stays booked, since it may have
  been charged. A refusal of the request (a wrong key, a wrong value, too
  many requests) is taken back.
- The prices are those of the OpenAI price list of December 2026: 30
  dollars for a million output tokens, 5 for a million input tokens. A
  square picture in medium quality is about 4.4 cents.
- Two programs that share a cache at the same moment can both pass the
  check; the ledger then shows more than the budget.
- A ledger line that cannot be read is an error, not zero dollars.

## Notes

- `SURFACE` and `SPRITE` add a sentence about the view, the light and the
  background to the prompt. The entry and `PLAN` show the whole text.
- A name that belongs to a model, or a `.png` that is not in the list of
  the folder, is not written over. A generated picture is replaced by a
  new one of the same name.
- The cached picture stays as the API sent it, also with the marks of its
  origin in it. The files of a surface are written new and carry none.
- Keep the cache out of a public repository when its prompts are private:
  beside each picture lies a `.json` with its request.
- An error of the API is named by its status, type and code. Its message
  is left out, since it repeats parts of a wrong key.
- The headers, cookies and parameters set through `HTTP.*` are cleared by
  a request, as with every call of REQ, and the timeout is changed.
- What is not here: changing a picture, several pictures at once, WebP
  and JPEG.

## Files

- `lib/texgen.jdb`
- `tests/jdlibs/texgen_selftest.jdb`, against an image API in the test
  itself
- `jdb/demos/jdlibs/texgen_demo.jdb`, offline, or with `--live` against
  the real API
