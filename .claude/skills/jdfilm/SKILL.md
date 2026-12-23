---
name: jdfilm
description: Make a film or animation that jdBasic renders live with SCENE - pop-up book, shadow theatre, music stage, explainers, top-10 races, story worlds. Use when Atomi asks for a film, an animation, a music video, a "Setup", or says "Film", "Animation", "Hasenfilm", "Kaiku traeumt". Holds the bar the result is judged by, the skeleton every film stands on, the way to verify without a window, and the recipes found so far.
---

# jdfilm - films that jdBasic renders live

## The bar (read this first, check it last)

These are Atomi's words. They are the acceptance test, not decoration.

- "jdBasic live rendern, keine frames aufzeichnen." The film runs in a window,
  from the script, in real time. Offline export exists only as a fallback.
- "Maximale Qualitaet, so wie bei dem Hasenfilm, immer bei 60fps als limit, so
  viel wie moeglich." 60 fps is the budget; everything below it is to be spent.
- "Wir wollen keinen Durchschnitt sondern das was man noch nicht gesehen hat."
- "Maximal anzahl von renderbaren objekten, noch mehr ideen reinpumpen."
- "Suess mit klamotten und gesicht und ausdruck." Figures have clothes, a face,
  an expression, hair that moves. "Mehr Details und Charakter. Dann lieber
  weniger" figures.
- "Wo es geht und sinn macht auch mit interaktion."

A film that is correct but sparse has failed. Before reporting, answer these in
the report, with numbers:

1. **Is the budget spent?** A frame under about 8 ms of script plus GPU at
   1920x1080 has room. Say what the room was spent on, or why it was left.
   A scene of a few thousand triangles is a sketch, not a film.
2. **What has nobody seen before?** Name the one idea of this film. If the
   answer is "it works", go back.
3. **Does every shot hold up as a still?** Look at close-ups, profiles and
   back views, not only the flattering angle.
4. **Does every figure have character?** Face, expression per mood, clothes of
   several parts, something that swings late.
5. **Is there a meaningful interaction?** If not, say why it makes no sense here.
6. **What was not checked?** Live playback, WarmUp, real keys, the looks nobody
   rendered. Say it plainly; never report a film as done that only ran in STILLS.

## Rules of the house

- Films live in `jdb/films/<name>/film.jdb`, music shows beside their song in
  `jdb/demos/sound/`. One film, one folder; assets in `assets/`, made by a
  `tools_assets.jdb` in jdBasic where possible.
- Never read or copy from `jdb/demos/gl/ErsterFilm/` into a tracked file and
  never commit that folder. `git add` explicit paths only.
- No window, sound or synthetic input on Atomi's desktop without telling him
  first. Verification is silent (below). The first live run is his, or announced.
- Never build `build/` while a film or an agent uses the exe.
- `jdbwrite` applies: lint every file (`--lint`), no builtin names as
  identifiers (hit so far: BAND, SECOND, PLACE, PUSH, SLICE, CHUNK, ROUND,
  SHIFT, DROP, SIGN, LONG, MID, COUNT, DAY), English only, comments say what the code does.
- A native compile (`-c`) leaves the exe, DLLs and `jdbasic_default.ttf` beside
  the script: remove them by name. `jdb/films/.gitignore` covers them.
- Ask before committing a film (test rule). Engine gaps become trakr tickets,
  the film works around them and says so.

## The skeleton

`jdb/films/template/film.jdb`. Copy it, leave everything below the line
`player` byte for byte, and write:

- `BuildWorld()` - everything is made here, nothing in a frame.
- `FilmFrame(f AS DOUBLE)` - the whole picture as a function of the frame
  number. No state that depends on which frames were shown: a late frame is
  left out, a still at frame 900 must equal frame 900 of the live run.
- `WarmUp()` - draws once what the film will ever draw (every hidden part
  visible, every emitter in flight, every lens path), before the clock starts.
  Without it the first shot stutters while shaders and buffers are made.
- `FilmKey(key_name$)` - the interaction. Keep the result a function of the
  clock plus a small eased state.
- `StartSound() AS BOOLEAN` - the sound starts after WarmUp, never before.

`FILM_MODE` (environment): PREVIEW (window, due-frame loop, counters of frames
over 17.5 and 33.4 ms), STILLS (`stills/fNNNN.png`, 960x540, no window),
EXPORT (`frames/`, 1920x1080, no sound; the fallback only).

A music show uses `STAGE3D` instead (`jdb/demos/sound/stage3d.jdb`): the song
calls `STAGE3D.OPEN` before `SOUND.INIT`, queues its score with SCORE, then
`STAGE3D.RUN`. The picture is a function of `SOUND.CYCLE()`.

## Verify without a window

1. STILLS at chosen frames, then `Read` the PNGs. Look at them; a run that
   exits 0 proves nothing about the picture.
2. A probe script for figures: portrait, profile, back, every mood. Delete it
   afterwards.
3. Music shows: `--stills dir` runs `SOUND.INIT "PULL"`, renders the sound per
   picture and snapshots chosen bars, silently.
4. Keys: a scripted key list (frame:KEY) in STILLS, as the pop-up film does.
5. Numbers from `SCENE.STATS()`: draw calls, triangles, warnings (must be 0),
   `gpu_ms`. Measure `gpu_ms` in bursts of consecutive stills at 1920x1080; a
   lone still after a pause reads several times too high.
6. Lint, then `-c` once and compare one still of each backend.
7. What stays unverified: PREVIEW, WarmUp, real keys. That goes into the report.

## How to spend the budget

- Many things of one kind are one instanced mesh: `"instances"` (n x 9) and
  `"instancecolors"`, rewritten per frame with vector math
  (`TRANSPOSE(STACK(0, ...))`), never in a FOR loop over the instances.
  1400 figures, 320 beads and 80 towers cost about 5 ms of script.
- Build arrays with `ZEROS` and fill by index; APPEND in a loop copies the
  array each time (100000 calls: 28 s).
- Soft shapes: `SCENE.MODEL("field", ...)` from melted balls. Bodies of
  revolution: `"lathe"`. Tubes and lines of a face: `"sweep"` with `"smooth"`.
  Cut-outs: `"extrude"`. Own triangles: `"geometry"` without `"normals"` gets
  them computed; unshared corners give folds (pleats).
- Lens: `"tonemap": "aces"`, `"antialias": "msaa"`, `"bloom"` on emissive
  above 1, `"aperture"`/`"focus"` for close shots (about 5 ms at 1080p - the
  first thing to lower when a live run is late), vignette.
- Particles are pure functions of the clock: `"start"` set to the clock fires
  a burst; `"drag"`, `"wander"`, `"floor"` make confetti and dust.
- `"basic"` shows instance colours unlit; instance colours multiply `"color"`,
  not `"emissive"`.
- A thin sheet takes `"side": "both"` on its material. The drawn look: material
  `"toon"` (steps, shadecolor, rim, highlight, highlightband for hair), mesh
  `"outline"` in pixels with `"outlinecolor"`, and the camera's posterize,
  halftone, speed lines and grain. A face is mixed on the GPU: geometry
  `"morph"` (named targets with normals), mesh `"weights"`.
- `SCENE.PRELOAD(scene, camera)` makes shaders and buffers before the clock.
- `IIF` evaluates both arms; a mixed whole/decimal array literal handed to a
  FUNC warns under `-c`.

## Figures

- Limbs hang along -y; a negative turn around x lifts to the front; a knee
  bends with a positive x turn. Feet are placed, legs solved by two-bone IK
  from hip to foot, so a bob of the body bends the knees.
- A face is separate parts on the head: eye (white, iris, dark upper half,
  light crescent, pupil, two highlights, lash, lower line), the bow of a shut
  happy eye, brows, mouths to switch between. One `Face(...)` call per frame.
- Everything that hangs (ponytail links, locks, ribbon, skirt) follows the
  body late: the same wave, sampled a little earlier.
- Seat face parts against the skull and check them in profile: a mouth that
  looks right from the front may stand out in front of the chin.
- Reference: `jdb/demos/sound/dancer3d.jdb` (BUILD, TINT, POSE).

## Recipes found so far

- **Music stage** - `jdb/demos/sound/stage3d.jdb` with `dream3d.jdb`: floor
  tiles, crowd, mirror ball, skyline from the FFT of `SOUND.GET_WAVE()`, cuts
  by bar, section names as extruded text made before the show.
- **Shadow theatre** - `jdb/films/shadow/film.jdb`: paper wound toward the
  camera with normals to the lamp, four close spots as one lamp, cards placed
  in screen units `k = 6 / (z + 6)`, foils as multiply meshes projected onto
  the paper, the reveal as an orbit behind the screen. The film predates three
  engine features a new one uses instead: material `"translucency"` with
  `"translucentcolor"` for a backlit sheet, light `"lightsize"` for shadows that
  soften with the distance of the card, and see-through casters
  (`"transparent"` `TRUE`) that colour the light as foils do.
- **Pop-up book** - `jdb/films/popup/film.jdb`: every piece driven only by the
  angle between its two pages. In a book that opens to 180 degrees only a tent
  across the fold stands alone (`a + l1 = c + l2`, l1 and l2 longer than a and
  c); everything else stands in a valley between a page and a panel or between
  two panels and must fold outward (a box is `l1 = c, l2 = a`); the inward
  branch cannot be reached from flat. Solve all parallel folds in the 2D cross
  section, parents first, vectorized. A floating layer is a low tent plus one
  leg per page; a chain of cards is `l1 = c', l2 = a'` repeated. All sheets of
  a card are one geometry with vertex colours. Threads of fixed length between
  moving points are honest and cheap. The film carries its own fold check
  (`POPUP_CHECK`); V-folds, rivets and dolls are judged by eye.
- **Figure from numbers** - `jdb/films/cast/`: `face3d.jdb` (a head as one
  mesh with slits and 15 targets), `figure3d.jdb` (spline, flat tapered tube),
  `atomia.jdb` (toon, outline, weights, tails that sway).

Add a recipe when a new kind of film has run, and correct one when it proved wrong.

## Fan-out

A film can go to an agent: its own folder, `.jdb` only, no build, no commit,
STILLS only, this skill as its brief. Give it the bar section in the prompt,
not only the path. Review what comes back against the six questions; a
hook denial an agent reports goes to Atomi, it is never worked around.
