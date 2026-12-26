# Unreleased (since the v1.4.0 refresh, 2ab6eb6a)

Not in a published asset yet, unless a line says so. The Linux and macOS
tarballs (Build 128)
also lack everything in the section "Refresh, Builds 129 to 132" of
[v1.4.0.md](v1.4.0.md).

## New

- **MCP: your own tools answer with pictures** (#1285): a handler of
  `--mcp --tools <dir>` may return a map with `"text"`, `"images"` (paths of
  PNG or JPG files) and `"error"`. It runs on the thread of `jdb_eval`, so it
  can draw a scene made there, and it is still there after `jdb_reset` and
  `jdb_loadws`. **Changed:** what a handler prints is part of its answer, and
  a call while a program of `jdb_load` runs answers `VM busy`.
- **SCENE: pictures without texture coordinates** (#1282): `"triplanar"` of a
  lit material lays its pictures along the three axes of the mesh, for rocks,
  terrain and the shapes of `SCENE.MODEL`. It moves, turns and bends with the
  mesh.
- **SCENE.PICTURE** (#1282) makes pictures for materials from one picture file:
  a tile without a seam, a normal map, a roughness map, darkened hollows, another
  size.
- **TEXGEN** (#1282), a new module: `TEXGEN.SURFACE` makes a tile without a seam,
  a normal map and a roughness map from a prompt, `TEXGEN.SPRITE` a picture
  with a transparent background, through the OpenAI image API. The same prompt
  is paid for once, a budget in dollars is checked before each request, and the
  key comes from `OPENAI_API_KEY` alone. Demo: `jdb/demos/jdlibs/texgen_demo.jdb`.
- **SCENE: pictures inside a glTF file** (#1870): `SCENE.LOAD` reads the
  pictures a `.glb` or `.gltf` holds itself, as Blender writes them: PNG, JPG
  and KTX2, in the binary part or as `data:` text. The texture keeps the
  bytes, so nothing is written to the disk; `"embedded"` tells how many they
  are. `SCENE.SAVE` writes them into the new `.glb`, `.gltf` or prefab. Before,
  such a model came out white. **Changed:** a glTF file whose picture lies
  outside its binary part or is wrong base64 text is an error now.
- **Demo: heroes from glTF files** (#1868): `jdb/demos/gl/gltf_heroes.jdb`
  loads four figures and a hall, plays the clips of another file on them and
  fades between movements.
- **SCENE: soft edges, discs, lamps close by, copies with their own look**
  (#1817): `SCENE.MODEL("extrude")` takes a `"bevel"` that rounds the edges of
  any outline, with corners that turn inward and with holes. `"disc"` is a flat
  round sheet. `"mindistance"` of a point or spot light keeps a wall beside the
  lamp from burning out. `SCENE.CLONE(node, TRUE)` gives the copy materials of
  its own, so one copy can fade or glow alone.
- **PHYSICS in the browser** (#1865): `OPENGL=1 JOLT=1 ./build_wasm.sh` builds
  the browser runtime with Jolt, `tools/get_jolt.sh web` makes the library for
  it. Without `JOLT=1` the runtime is as before.
- **SCENE: sprites and a fly camera** (#1864): the node `"sprite"` shows a
  picture that always faces the camera, sized in units of the world or in
  pixels, with an anchor point. `SCENE.FLY` turns a camera on its place and
  moves it where it looks. Demo: `jdb/demos/gl/sprite_valley.jdb`.
- **SCENE: own surfaces in GLSL** (#1863): the material `"shader"` takes a
  `"surface"`, a text with `void surface(inout Surface s)`, and `"values"`, the
  numbers it reads. The engine adds light, shadows and fog, and the same text
  runs on the desktop and in the browser. A mistake is a warning with the line
  of the text. Demo: `jdb/demos/gl/shader_garden.jdb`.
- **TEXT ... ENDTEXT** (#1863): `TEXT name$` on a line of its own declares a
  string with the lines up to `ENDTEXT` as its value, without escapes. The
  indentation of `ENDTEXT` is taken off each line. `PRETTY` and `jdb-fix`
  leave the lines as they are.
- **SCENE: mirrors, monitors and maps** (#1862): a `"texture"` can hold a
  picture the engine draws. `"camera"` shows what a camera sees, `"mirror"`
  what the plane of a mesh mirrors, with `"width"`, `"height"`, `"scene"` and
  `"live"`. The pictures are drawn before the drawing that shows them, a
  picture that shows itself shows its last state, and `SCENE.STATS` counts
  them as `"targets"` and `"target_calls"`. Demo:
  `jdb/demos/gl/mirror_room.jdb`.

- **GL.FULLSCREEN and a render size for GL windows** (#1779):
  `GL.FULLSCREEN(on, [width, height])` lays the GL window over the display
  without changing the display's mode; with a size everything is drawn in it
  and `GL.FLIP` scales it to the window, so a 4K display can show a 1080p
  drawing. The mouse then counts in the pixels of the drawing.
- **GL.BLENDFUNC** (#1752): sets how a colour is laid over the one that is
  there, by a mode (`"ALPHA"`, `"ADD"`, `"PREMULTIPLIED"`, `"REPLACE"`) or
  by two factors; `GL.ENABLE("BLEND")` alone overwrites.
- **PHYSICS.PLACES** (#1749): reads position, rotation and scale of many
  bodies in one call, in the form `"instances"` of a mesh takes.
- **GUI tests as text** (#1761): the library module `CDP` reads and drives
  a web page in Chrome, Chromium or Edge over the DevTools Protocol, and
  `DESK` a native Windows window through window messages, both as one line
  per control with role, name, value and states, with clicks, typing and
  waits by role and name and no picture. The build flag `UIA`
  (`OS.FEATURE("UIA")`, Windows) adds `UIA.DUMP$`, `UIA.AT$`, `UIA.ACT`
  and `UIA.SET`, a client for Windows UI Automation that reaches programs
  which draw their own controls, on both backends. The Windows packs are
  built without `UIA` so far.
- **Compressed glTF and KTX2 pictures in SCENE** (#1446): the build flag
  `MESHOPT` (with `OPENGL`; `OS.FEATURE("MESHOPT")`) compiles in the decoder
  of meshoptimizer v1.3 (MIT, `libs/meshoptimizer`), and `SCENE.LOAD`
  decodes `EXT_meshopt_compression` and `KHR_meshopt_compression`; without
  it a file that requires them is an error and one that only uses them loads
  its uncompressed fallback. `KHR_draco_mesh_compression` loads its fallback
  or is an error naming the extension and the file. Textures read KTX2
  files with RGBA8, BC1, BC3 and BC7 levels without supercompression, also
  as the picture of `KHR_texture_basisu`; Basis Universal, zstd and zlib are
  refused with the reason in the warning.
  The Windows packs of the refresh are built without `MESHOPT`; they read
  KTX2 pictures and the uncompressed fallback of a compressed glTF.

## Fixed

- **FILE.COPY and FILE.MOVE of an empty file on Linux and macOS** (#1894): failed with `Cannot write`; the copy is made now, with 0 bytes.
- **A typed FUNC that ends without RETURN answers the zero of its kind**
  (#1794), on both backends: 0, FALSE, the empty text, the empty date, an
  empty array or map, a new instance of a TYPE. A compiled `FUNC ... AS DATE`
  without RETURN no longer ends the program with `CDATE: "" is not a date`. A bare `RETURN` and `EXITFUNC` answer the same zero.
- **A .jdpb is checked for the depth of the value stack** (#1751) before it
  runs: an instruction that could take more values than the stack holds on
  some path is refused with `invalid p-code`, where a crafted file used to
  end the process.
- **HTTP.SERVER hands a handler the raw body of a multipart/form-data
  request** (#1402) in `"body"`, as for every other content type; it was
  empty before.
- **SCHEMA no longer takes a field map with a field `kind` for a built
  schema** (#1643): a schema made by `SCHEMA.NEW` carries a mark of its own,
  and `SCHEMA.ISSCHEMA(m)` tells.
- **Compiled, a missing key as the fallback of `??` stores the empty text**
  (#1787): `s$ = m{"a"} ?? m{"b"}` with both keys missing no longer stores
  the text `NONE`.
- **NONE handed to a builtin as a text argument reads as the empty text**
  (#1787), on both backends: `UCASE$(m{"missing"})` is `""`, where it was the
  text `NONE` interpreted, and `PATH.JOIN$`, `INSERT$`, `REPLACE$`, `JOIN` and
  the other text-taking builtins agree. `TYPEOF`, `ISNONE`, `STR$` and `PRINT`
  still see NONE.
- **Compiled, NONE handed to a builtin no longer leaks 64 bytes a call**
  (#1872), as a text argument (`UCASE$`, `LEFT$`, ...) or as an array
  argument (`SORT`, `JOIN`, `REVERSE`, ...). Compiled `FILLV` and `COPYV`
  raise on NONE as the array to write into, as the interpreter does.
- **Compiled, a FUNC AS a TYPE that answers an instance it made no longer
  leaks it** (#1874, about 1.1 KB a call): the variable or DIM that takes the
  answer owns it and lets go of it at its next write or at the end of its
  frame; an answer read only for a number member, handed to a FUNC or SUB
  that only reads it, or not taken at all goes after that use. SUB DISPOSE
  runs once on each such instance, as interpreted.
- **Compiled, a TYPE instance lets go of its array and map members**
  (#1880): an instance that is freed (a local at the end of its frame, an
  answer replaced in a loop) no longer leaves the containers of its members
  AS ARRAY or AS MAP behind, and a member written in a loop lets go of the
  container it held. A container read out of a member outlives the instance.
- **Compiled, OUTPUT.CAPTURE also holds what EXECUTE and EVAL print** (#1227)
  while it is open, in order with the program's own `PRINT`.
- **HTTP client calls on a url whose port does not parse raise an error**
  (#1844): `HTTP.GET$("http://127.0.0.1:abc/")` and the other client calls
  raise "HTTP: invalid host or port in url: host:port", which TRY catches,
  instead of crashing.
- **Interpreted FOR reads its end value and STEP once** (#1241), when the
  loop starts, as compiled programs do: a body that grows the array whose
  `LEN` is the end value no longer changes how often the loop runs.
- **FOR with a STEP that is not a literal counts in the direction of its sign**:
  `FOR i = 3 TO 1 STEP s` with `s = -1` ran no pass on both backends.
- **Compiled, TRUE and FALSE go into a variable declared as a number only at
  its DIM** (#1645): `DIM x AS INTEGER = TRUE` holds the number 1, as
  interpreted, and a later `x = TRUE` is refused by -c; a flag is declared
  `AS BOOLEAN`. The 45 programs of the repository that kept flags in
  `AS INTEGER` variables declare them `AS BOOLEAN`.
- **GUI.FLAG names** (#1056): the reference lists the 23 window flags as the
  code spells them, without underscores (`NOTITLEBAR`, `NORESIZE`, ...); six
  demos that used `NO_TITLEBAR`-style names and got no flag use the right ones.
- **`backup_snap.jdb` doubles a single quote in the copy path** (#1481).
- **The memory check no longer hangs and two checks run at once** (#1753):
  every pattern run has a time limit (`JDB_LEAK_TIMEOUT`, 180 s) and reports
  TIMEOUT; the leak server takes a free port per worktree (`JDB_LEAK_PORT`)
  and reports PORT-TAKEN.
- **Compiled, four more forms agree with the interpreter**:
  `COPYV` and `FILLV` with a text value are refused at compile time (#1377);
  a global `DIM mask AS ARRAY = (a > n) * 1.0` holds an array (#1748); a
  whole number from a JSON cell goes into an `AS INTEGER` variable (#1517);
  `STR$(m[0])` of a matrix row
  answers an array of texts (#1831).
- **Compiled `DIM s[n] AS STRING` in a FUNC no longer leaks** a copy of the
  empty text per cell on every call, and takes a size from `AWAIT` (#1774).
- **Compiled: a function reference from an array cell takes an ARRAY
  argument** (#1848): called with an ARRAY it crashed with an access
  violation; the FUNC now receives the array.
- **Compiled: a text written into an event's array keeps its variable
  intact** (#1512): a handler doing `info[0] = shared$` freed the
  variable's text when the event was done (exit 127); the array takes its
  own copy.
- **ASYNC FUNC calls a function reference in a local or a parameter**
  (#1847): interpreted it raised "Undefined function: <NAME>", also for a
  method of a local object; it now behaves as in a plain FUNC.
- **A .jdpb gets its arguments and exit code** (#1754): `jdBasic prog.jdpb
  a b` fills `OS.ARGS()` and ends with the code of `END n`, as the source
  run does; `--pcode` compiles programs that IMPORT with the modules in the
  file, and refuses a missing module with its name.
- **`--pcode -o file prog.jdb` writes the .jdpb to `file`** (#1854); before,
  it always went beside the source.
- **Compiled: handed texts no longer leak at six more places** (#1792): a
  text a FUNC made for its caller is let go when it is handed to `IIF`, to a
  TYPE method, to a call through a function variable, to `??` in the RETURN
  of a STRING FUNC, to an array literal with a VARIANT cell, or to `APPEND`
  into an array that owns its texts (130-260 bytes per call before).
  `a = APPEND(a, f())` on an array that does not own its texts still keeps
  the text; that needs texts that carry their owner (#1511).

- **A compiled ASYNC FUNC refuses the program's thread builtins** (#1820):
  windows and screen, `CLS`, `INKEY$`, `WAITKEY$`, GFX, SCENE, TAPE, GUI,
  forms and dialogs, sound and MIDI, COM, Python and `HTTP.SERVER.START`
  raise the interpreter's message in a compiled task too, also in a FUNC it
  calls through a reference. Compiled `SCENE.*` and `TAPE.*` no longer let a
  task own a scene or a tape: they belong to the program's thread on both
  backends.

- **A url with user:password@ is refused; a closed stream lets go of its
  file** (#1834, #1825): every HTTP client call refuses a url with a
  `user:password@` (or a `token@`) before the host, with an error that shows
  neither, blocking and async on both backends; before, a password made the
  call crash and a token went out in the name lookup. Send credentials with
  `HTTP.SETHEADER("Authorization", ...)`. Closing the channel that
  `FILE.STREAM_TAIL` or `FILE.STREAM_LINES` writes into closes the file
  before `CHAN.CLOSE` returns, so a `KILL` right after it works on Windows.

- **CHAN.SELECT wakes at once; THREAD.GETRESULT lets the server run**
  (#1828, #1829): `CHAN.SELECT` wakes as soon as one of its channels gets a
  value or is closed, where it looked every millisecond and woke up to
  15.6 ms late on Windows (200 round trips: 2.4 s before, 2 ms now).
  `THREAD.GETRESULT` and `CHAN.SELECT` let an `HTTP.SERVER` handler run
  while they wait, as `AWAIT` and `CHAN.RECV` do. Both backends.

- **RANDOMSEED spreads, RND has 53 bits** (#1836): `RND`, `RANDOM` and
  `SHUFFLE` draw from xoshiro256** (the generator of `RNG.NEW`), which
  `RANDOMSEED` fills through splitmix64, the same code on both backends.
  The first number after `RANDOMSEED(NOW_EPOCH())` changes from second to
  second (before, ten neighbouring seeds gave first values within 0.001 of
  each other and `RANDOM(1, 101)` gave 21 ten times), a value has 53 random
  bits instead of 15, and a seed gives the same numbers on every platform.
  A program that seeds gets a different sequence than with 1.4 once.
  `RND` and `RANDOM` never answer their upper end; the reference said they
  could.

- **NET and SQL handles shared by a task and the program** (#1826): a call
  keeps its socket or connection alive while it runs, so `NET.CLOSE` in
  the other thread ends a wait with "<NAME>: socket N was closed while the
  call waited" and `SQL.CLOSE` lets a query in flight finish, where they
  freed it under the call. `HTTP.SERVER.ON_NOTFOUND` raises while the
  server runs, like `ON_GET`. Interpreted, `CLS`, `INKEY$` and `WAITKEY$`
  refuse in an `ASYNC FUNC`.

- **ERR is 1 in a CATCH on both backends** (#1821): a compiled program
  answers `ERR = 1` for every caught error, as the interpreter does, where
  it showed 99 after a failed `AWAIT` and 5, 11, 12, 13 or 24 for some
  runtime builtins (`CODEC.*`, `DOT`, an index out of bounds). The error's
  own number stays in the report of an error no `CATCH` handles.

- **Compiled REGEX errors name the builtin** (#1738): an invalid pattern
  in `REGEX.FINDALL`, `REGEX.REPLACE$` and `REGEX_REPLACE$` raises with the
  builtin's name in front, as the interpreter does
  (`REGEX.FINDALL: REGEX: "(" is not a valid regular expression`).

- **AWAIT wakes when the task ends** (#1819): `AWAIT` and
  `THREAD.GETRESULT` wait for the task to finish instead of looking every
  millisecond, which on Windows is a 15.6 ms timer step: a short task
  spawned and awaited one after another went from 64 to about 900 tasks/s
  interpreted and about 9000 tasks/s compiled.

- **Compiled OS.WAIT into a typed variable; a pipe into a capturing
  lambda** (#1756, #1784): `-c` accepts `OS.WAIT` into a variable declared
  `AS INTEGER` or `AS DOUBLE` (the exit code, or `NONE` after a timeout).
  `v |> fn` with `fn` holding a `LAMBDA USE(...)` calls the lambda in the
  interpreter too, where it raised "Invalid function reference"; an array on
  the left still goes in value by value.

- **Interpreted ASYNC FUNC has the program's builtins** (#1755, #1764): a
  task gets the builtins of the program that starts it, so `DET` and the
  other numerics, `NET.*`, `SQL.*` (with `SQLITE`), `UIA.*` (with `UIA`)
  and `OS.ARGS` work inside an interpreted `ASYNC FUNC` as they did
  compiled. The builtins that belong to the program's thread (windows and
  the screen, forms and dialogs, sound and MIDI, COM, Python) and
  `HTTP.SERVER.START` refuse to run in a task with an error `TRY` catches;
  the reference lists them. Starting many tasks at once costs about 0.6 ms
  more per task.

- **JSON.PARSE raises on malformed JSON** (#1642): `JSON.PARSE`,
  `JSON.PARSE$` and `MAP.FROM` raise "JSON.PARSE: <what> at offset N (line
  L, column C)" for a text that is not one complete JSON value, an empty
  text included, on both backends, where a broken document gave `{}`, a
  partial map or `NONE`. `LOADWS` of a broken workspace file prints that
  message and returns. `LLMAPI` treats an empty tool-call `arguments` as
  `{}`.

- **AWAIT raises a failed HTTP request** (#1760): a task of
  `HTTP.GET_ASYNC`, `HTTP.POST_ASYNC` or `HTTP.PUT_ASYNC` whose request got
  no response raises its error at `AWAIT`, on both backends, where it
  answered the text `ERROR: ...`.

- **Compiled SUM, MIN and MAX of an expression or a text** (#1797): a
  reducer of an expression that answers a number (`SUM(x + 1)`), and `MIN`
  or `MAX` of a text, answer what the interpreter answers, where the
  compiled program ended with exit 139.

- **SCENE.STATS warns about a picture that cannot be opened while its mesh is
  outside the view** (#1403): the warning came only once the mesh was drawn.

- **SCENE: a weak depth of field costs less** (#1777): the blur looks only as
  far around a pixel as a surface nearby can spread, so its cost follows the
  strength of the blur. With an `"aperture"` of 0.9 a close shot at 1920x1080
  took 8 to 9 ms of the graphics card in a frame export where it took 31 to
  38. The widest blur is not faster; a channel can differ by 1 of 255.

- **Compiled, Windows: a program that calls SCENE.SNAPSHOT without a window
  keeps its exit code** (#1750): it ended with 122 whatever it asked for when
  it ran on the full pack's runtime. The GL contexts now close before the
  process ends, as the window and the audio device do.

- **SCENE in the browser: bloom glows in every picture, and a window after
  `SCENE.SNAPSHOT` shows its picture** (#1842): after a change of the picture's
  size the lens fell back to colours up to white, and bloom added nothing. A
  `GL.WINDOW` opened after a snapshot stayed black, and `GL.CLOSE` after it
  ended the program with an exception. A picture drawn across a turn of the
  page (every 50 ms, or a `SLEEP`) lost what was drawn before the turn.

- **SCENE.STATS names the samples `"msaa"` draws with** (#1842): a GL context
  that draws 4 samples where 2 were asked for was reported with 2.

- **KILL says why it cannot delete** (#1803): a file `KILL` cannot delete
  raises "Cannot delete <path>: <why>" (no such file, the file is open in
  another program, the file is read-only) on both backends; the compiled
  `KILL` raised nothing before and left the file in place. A hidden file,
  such as Excel's `~$` owner file, is deleted like any other.
  On Linux and macOS a link to a directory is deleted, the directory stays.

- **Compiled, Windows: OUTPUT.CAPTURE while other programs capture**
  (#1802): the capture file gets a name no other process holds, so a capture
  no longer comes back empty, and `OUTPUT.CAPTURE_BEGIN` no longer fails to
  start, when several compiled programs capture at the same time.

- **AWAIT raises the error of a failed ASYNC FUNC** (#1627): an error the
  function raised and did not catch is raised again by `AWAIT` and
  `THREAD.GETRESULT`, with the function's message in `ERRMSG$` and its
  code in `ERR` (compiled, a runtime error such as an index out of range
  keeps its 13), so `TRY ... CATCH` around the `AWAIT` catches it and uncaught
  it ends the program. Before, the interpreter answered the text
  `ERROR: ...` and a compiled program `0`. A function that returns a text
  starting with `ERROR:` answers that text as before. Compiled, `THROW` of a
  number (`THROW 42`) raises the error `42` instead of crashing.
- **Loop variables inside a FUNC or SUB** (#1640): interpreted, the
  variable of a `FOR` or `FOR EACH` in a FUNC or SUB that declares it
  neither with `DIM` nor as a parameter is now always a local of the FUNC.
  Before, the loop wrote a global of that name that the main file declared
  with `DIM`, and a module FUNC wrote the importing program's global
  (`FOR k = 1 TO 5` in a module left the program's `k` at 6). This reverses
  the interpreter half of #1251; top-level loops are unchanged. Compiled,
  such a loop still counts with the global, and `-c` now warns about each
  one with its file, line, variable and FUNC. `DIM` the variable in the FUNC
  for the same result on both backends.
- **FINALLY on every way out:** `RETURN`, `EXITFUNC`, `EXITSUB`, `EXITFOR`,
  `EXITDO`, `CONTINUEFOR`, `CONTINUEDO` and `EXITSWITCH` out of a TRY or
  CATCH block run its FINALLY, nested ones innermost first, on both
  backends; a `RETURN` value is computed before FINALLY runs. An exit out of
  a FINALLY that passes an error on no longer drops that error (#1743).
- **Node Bus, lan scope:** the key proof of the handshake now covers its
  direction and the ids of both nodes besides both nonces, so a node can no
  longer be made to accept its own answer, or the answer of another node
  with the key, as the proof of a node that does not have the key (#1707).
  A lan node of this version does not link with lan nodes of earlier
  versions: it speaks handshake version 2, closes a link that speaks
  another one and says so on stderr. The local scope is unchanged.
- **Node Bus, lan scope:** a link whose HELLO names a node no longer takes
  `NODE.SEND`, `NODE.CALL` or subscriptions for that node before the key
  is proven, so a host without the key cannot catch them with a HELLO
  alone; a lan link that has not proven the key within 5 seconds is
  closed, and so is a proven link that sends HELLO, WELCOME or AUTH again.
  A node that answers a dial with another handshake version is not dialed
  again for 30 seconds and named on stderr once (#1744). Before the proof a
  frame holds at most 64 KiB instead of 64 MiB, and a node keeps at most 64
  inbound lan connections in the handshake, 8 from one address, and closes
  further ones at once
  (#1708).
- **Node Bus, lan scope:** dialing a lan node no longer blocks the I/O
  thread, so beacons naming an address that does not answer no longer stall
  every `NODE.*` and `TOPIC.*` call for 2 s per dial. At most 64 dials (8 to
  one address) are in the handshake at once, a node whose dial failed before
  the key was proven is not dialed again for 5 s (`NODE.SEND` and
  `NODE.CALL` to it fail at once meanwhile), a call over such a dial fails
  when it closes, and the messages it held are dropped with `NODE.ERROR$`
  saying so. Subscriptions attach to a lan node once the key is proven. A
  node keeps the address it was first heard from, a LEAVE beacon counts only
  from there and does not drop a node with a proven link, and beacons with
  more than 256 topics, a topic over 256 bytes or an id over 64 bytes are
  ignored (#1711).
- **Linux and macOS:** `NET.*` waits on a socket with poll, so a socket
  whose descriptor lies past 1024, in a process allowed to open that many
  files, no longer writes outside the descriptor set of select (#1710).
- **Compiled:** a key written through a map from `JSON.PARSE` that sits in
  a cell of a native map or array (`outer{"cmd"}{"log"} = 5`, also further
  down a chain or on a VARIANT parameter) goes into that map, as in the
  interpreter; it was the error `Cannot index into -nan` (#1641).
- **Linux:** `FILE.COPY` of a file onto itself with overwrite `TRUE` no
  longer empties the file (#1538, c4e1092a); `FILE.LIST` with extended info
  lists a symbolic link to a file as `LINK` (#1536, bb1b010f).
- **Compiled:** an array from `JSON.PARSE` joined with a text with `+`
  answers the array of joined cells, as in the interpreter, where the
  program asks for an array: a variable or parameter declared `AS ARRAY`
  or `AS VARIANT`, a FUNC declared so, and `JSON.STRINGIFY$`; also read
  through a key of the call, a map or array cell that holds it or a
  VARIANT, and with nested rows. It was the whole array written as one
  text, which it still is where the program asks for a text (#1644).
- **Changes what a program answers:** `^` binds tighter than a minus in
  front of it, as in VB and mathematics: `-2 ^ 2` is `-4` and `-x ^ 2` is
  `-(x ^ 2)`; it was `4`. Write `(-2) ^ 2` for the old answer (#1497).
- **Changes what a program prints:** `PRINT` and `STR$` write a value other
  than 0 whose six decimals are all 0 with an exponent (`1e-07`); it was
  `0` (#1501).
- `SUM` of a map is an error on both backends, where the interpreter
  answered 0 and a compiled program crashed; `SUM(MAP.VALUES(m))` adds the
  values (#1677).
- The cells of `DIM s[n] AS STRING` start as the empty text and those of
  `DIM b[n] AS BOOLEAN` as `FALSE`; they were the number 0 (#1155).
- `CVDATE` and `CDATE` read ISO 8601: a time after `T`, a fraction of the
  second, `Z` and offsets such as `+05:00`; anything else after the time is
  the error the reference promises (#1389).
- **Compiled:** the literal `NONE` into a text variable is refused
  (#1394); the hint for a DOUBLE into an INTEGER names `CLNG` (#1371).
- A call through a parameter `AS VARIANT` that has the name of a FUNC of
  the program is refused before the program runs; it called the FUNC and
  ignored the reference passed in (#1253).
- **Compiled:** in a program with a declaration `AS VARIANT`, `MAP.EXISTS`
  on a map of the program asks the map itself. It copied the whole map
  for every call, 3 ms for a map holding 300000 numbers (#1778).
- **Compiled:** `MAP.SIZE` and `MAP.KEYS` on a map of the program read the
  map itself and no longer copy it for every call (#1782).
- **Compiled:** `MAP.EXISTS` with a variable declared as a number or as a
  text as its first argument is refused; it crashed the program (#1780).
- **Modules:** a call through a parameter of a module function calls what
  the parameter holds, also when the importing program has a FUNC or SUB of
  that name. It called the program's FUNC, compiled always and interpreted
  for a direct call (#1775).
- **TYPE:** a member declared AS another TYPE runs that type's `SUB INIT()`
  when its owner is made, before the owner's `INIT`, on both backends.
  Types that hold each other as members are refused before the program
  runs. In the interpreter a member's `DISPOSE` runs after its owner's (#1148).
- **Text variables never hold NONE (changed behaviour):** a store of `NONE`
  into a name ending in `$` or declared `AS STRING` (variable, parameter,
  TYPE member, answer of a text FUNC) makes the empty text, on both
  backends. Before, `s$ = m{"missing"}` left NONE interpreted and the text
  `NONE` or `0` compiled. A program that tested `ISNONE(s$)` or
  `TYPEOF(s$) = "NONE"` tests the read itself now (`m{"k"} = NONE`,
  `MAP.EXISTS`) or keeps it `AS VARIANT`. Stored bytecode (`.jdpb`) has to
  be written again with this build (#1394).
- **Compiled, a wrong kind in a typed variable raises (changed behaviour):** a
  value whose kind only the run knows (a map field, a `VARIANT`, a cell or
  field of one, the answer of a `FUNC ... AS VARIANT`) stored into a number,
  truth or text variable, parameter or `FUNC` answer is checked. A text or an
  array in a number slot raises `STRING cannot be kept in a variable or FUNC
  declared AS INTEGER; convert it or declare it AS VARIANT`, which `TRY`
  catches. Before, a text read as `0` (or its number when handed to a
  parameter) and an array could arrive as the bits of its pointer. Write
  `CINT(m{"n"})`, `CDBL`, `VAL` or `STR$` around the read. `-c` prints how
  many such places a program has; `JDB_VARIANT_WARN=1` lists them. The
  interpreter is unchanged (#1263).
- **Compiled, a `FOR` counter without `DIM`:** it counts as a `DOUBLE` when the
  start value or the `STEP` is one (`FOR x = 0.5 TO 2`, `STEP 0.5`, a `DOUBLE`
  variable, a division), as the interpreter does; else in whole numbers.
  Before, `FOR y = 1 TO 2 STEP 0.5` without a `DIM` never ended and a
  fractional start lost its fraction. A whole counter against an end value
  with a fraction stops where the interpreter stops, also counting down
  (`FOR i = 3 TO 0.5 STEP -1` ended at -1). A start value or `STEP` of unknown
  kind (a map field, a `VARIANT`) that has a fraction raises `FOR G: the STEP
  is not a whole number; DIM the counter AS DOUBLE` (#1264).
