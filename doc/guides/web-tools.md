# The web editors: sprites, maps, music

[Docs home](../README.md) · [Tour](../tour.md) · [Language reference](../languages.md) · [Graphics and games](graphics-games.md)

[jdbasic.org/live](https://jdbasic.org/live/index.html) has three editors for
the parts of a game that are not code: one for sprites, one for tile maps, one
for songs. They are jdBasic programs, run in the browser without an
installation, and save plain files that a program of your own can load.

Open them with **Examples**, group **Tools**. This guide takes each editor in
turn: a first round of five minutes, then everything it can do, then its keys.
The last two chapters show how to load the results in a program and what stands
in the files.

## Before you start

* **Your files stay in your browser.** What you save lies in the panel
  **Files**, on this computer and in this browser only. **Download** there
  copies a file to your computer, **Add files** brings one in.
* **Undo** goes back up to 100 steps, 60 in the map editor: Ctrl+Z, and Ctrl+Y
  for the way forward.
* **Esc** closes a menu or a dialog, and otherwise the editor. It asks first
  when something is not saved.
* **Help** and the key F1 open the chapter of the editor beside it. In the music
  editor the guide is an entry of the menu **Help**.
* On a phone turn the screen sideways. The editors work with a finger, but
  their text is small there.

## Sprite editor

![The sprite editor with a creature in two frames, the frame before shining through in red](../img/web_sprite.png)

Draws figures of 8 x 8 to 64 x 64 pixels, with up to 32 frames, 4 layers and
256 colours.

### Sprites: the first five minutes

1. **Picture > Random figures...** shows twelve figures. Press **Take** under
   one you like. It is drawn in colours of the palette.
2. Open the tab **Frames** and press **Copy**. The strip below the picture now
   holds two frames, and you are on the second.
3. Change a few pixels with **Pen** and **Eraser**, for example the legs. The
   frame before can shine through while you draw: **Ghosts...**
4. Press **Play**. The preview at the top right shows the animation. The slider
   **a second** sets its speed.
5. Press **Save** and keep the name `sprite`. That writes `sprite.png` and
   `sprite.json`.
6. Leave the editor with Esc, open **Examples > Walking figure** and run it:
   your figure walks with the arrow keys.

### Sprites: drawing

| Tool | What it does |
|---|---|
| Pen, Eraser | Draw and erase, with a brush of 1 to 8 pixels. |
| Line, Rectangle, Ellipse | Drag from one end to the other. **Filled** fills the last two. |
| Fill | Fills an area of one colour. |
| Dither | Draws in a pattern of dots or lines, for soft transitions. |
| Spray | Scatters pixels, more the longer you hold. |
| Lighter, Darker | Move a pixel to the next lighter or darker colour of the palette. |
| Pick | Takes the colour under the pointer. |
| Select | Marks a part to copy, cut, paste, move, mirror or delete. |
| Hand | Moves the view when it is enlarged. |

* **Mirror while drawing** repeats each stroke on the other side, left and
  right, top and bottom, or both.
* **3 x 3** shows the picture nine times side by side, to see whether it
  repeats without a seam.
* The menu **Picture** mirrors, flips and rotates, draws an **Outline** or a
  **Shadow** in colour A, and changes the size. The arrow keys move the whole
  picture; what leaves on one side comes back on the other.

### Sprites: colours

Two colours are at hand, A and B. You draw with A, X swaps them, and a click in
the palette chooses A. The first field of the palette is transparent.

* **Ready palettes...** has DB32, DB16, PICO-8, Sweetie 16, Endesga 32, NES,
  C64, CGA, ZX Spectrum, Game Boy and 16 greys. The picture either takes the
  nearest colours of the new palette or keeps its colour numbers.
* **Load palette...** and **Save palette...** read and write `.hex` and `.gpl`
  files. [lospec.com](https://lospec.com/palette-list) has many to download.
* **Colour ramp...** adds the steps between A and B to the palette.
* **Replace colour...** turns B into A, in this frame or in the whole drawing.
* The sliders of the tab **Colour** change colour A everywhere it is used.

### Sprites: layers, frames and clips

* **Layers**: up to four, each with a name, shown or hidden. Every layer runs
  through all frames, so a body and a weapon can be drawn apart. **Merge** joins
  a layer with the one below.
* **Frames**: new, copy, delete, change the order. **x as long** lets a single
  frame stay longer than the others.
* **Ghosts**: up to three frames before in red and three after in green shine
  through where the picture is empty.
* **Clips**: named animations. Press **Add...**, choose a name, press the frames
  in the order they play, then set the speed, the direction (forward, backward,
  ping-pong) and whether it repeats. The example *Walking figure* plays clips
  named `idle`, `walk` and `jump`.

### Sprites: files in and out

* **Import picture...** takes a PNG, JPG, BMP or GIF from your files, scales it
  to the size of the frame and draws it in the colours of the palette.
* **Export GIF...** writes an animated GIF, enlarged up to 8 times.
* **Export program...** writes a program that holds the figure in its own text
  and needs no other file. Copy its upper part into your game: `MakeSprite()`
  answers the finished sprite.
* **Open...** also takes a sprite sheet from elsewhere; set the width and height
  of a frame there.
* **Open...** lists your files first, then the figures of the game *Three
  Bunnies*. **Save** writes your own copy into your files, and the game takes
  that copy from its next start. Delete the copy to get the old picture back.
* **Tiles of a set...** opens a few tiles of a tile set, up to 64 x 64 pixels.
  Choose a set, drag over the tiles and press **Draw these**. Tiles that move
  come as frames. **Save** puts them back into their place in the set and leaves
  every other tile as it was; **Save as...** writes them as a picture of their
  own.

### Sprites: keys

| Key | |
|---|---|
| P E F L R O | pen, eraser, fill, line, rectangle, ellipse |
| S D I M H | spray, dither, pick, select, hand |
| X | swaps the colours A and B |
| , and . | the frame before, the next frame |
| Space | plays and stops |
| + and - | zoom |
| Arrows | move the picture by a pixel |
| Delete | empties the selection |
| Ctrl with Z Y S | undo, redo, save |
| Ctrl with X C V A | cut, copy, paste, select all |

## Map editor

![The map editor with an island made from a seed, and the list of terrains](../img/web_map.png)

Paints maps of up to 128 x 128 tiles in up to 8 layers. Two tile sets of 16 x 16
pixels are there from the start: `outdoor.png` with meadow, water, paths,
cliffs, trees and houses, `indoor.png` with walls, floors, furniture and
everything a dungeon needs.

### Maps: the first five minutes

1. Open **Make > Island...** and press **Make**. **Another one** makes the next.
   Close the dialog when you like the map.
2. Press **Walk** at the top. The arrow keys walk through the map, a finger uses
   the round pad. Esc returns to the drawing.
3. Open the tab **Terrain** on the right, choose **Path** and draw over the
   meadow. The edges and corners find the fitting tiles by themselves.
4. Open the tab **Stamps**, choose a tree or a house and press on the map to put
   it there.
5. Press **Save** and keep the name `map`. That writes `map.json` and puts the
   tile set beside it.
6. Leave with Esc, open **Examples > Scrolling map** and run it: it shows your
   map.

### Maps: painting

| Tool | What it does |
|---|---|
| Pen, Eraser | Paint and erase, 1 to 4 cells wide. |
| Rect | Fills the rectangle you drag. |
| Fill | Fills an area of one kind. |
| Pick | Takes the tile under the pointer, with its terrain and layer. |
| Hand | Moves the view. The right mouse button does so with every tool. |
| Select | Marks cells to copy, cut, paste, fill, mirror, flip or drag. **All layers** takes every layer along. |
| Objects | Puts in a start, coins, enemies, doors and texts. |

The tabs on the right choose what the tools paint with:

* **Tiles**: single tiles, or several at once when you drag over them. The
  arrows go through the groups of the set.
* **Terrain**: ground whose edges follow. Switch off **Edges follow** below the
  map to paint without that.
* **Stamps**: things of several tiles, such as a tree. **Top above figure** puts
  the upper part on a layer in front of the figure, which then walks behind the
  tree. **From selection** keeps the cells you marked as a stamp of your own.
* **Mix**: takes tiles at random, so that a meadow does not look like wallpaper.
  **New mix** makes one from the tiles you marked, **Weights...** sets how often
  each comes.

### Maps: layers

The list on the left shows them as they lie on each other. The small button
beside a name hides a layer. **Layer...** gives it a name, a strength and a
place in the order; **Above the figure** draws it in front of whoever walks.

Two things stop a figure: every tile on a layer named `solid`, and every tile
marked with **Mark solid** in the tab Tiles. The button **Solid** on the left
shows all of them.

### Maps: things that move and things that happen

* **Moving...** in the tab Tiles lets the tiles you marked show one after the
  other, for water or a torch. The water of the ready set moves already.
* **Objects** are points or areas with a kind and properties. **Edit...**
  changes them. While you walk, a coin is collected, a text appears, an enemy
  sends the figure back to the start, and a door leads to the object whose name
  stands in its property `to`. The kind `own` is for your own program.

### Maps: made by the editor

**Make** builds a whole map: **Island** and **Forest** with the outdoor set,
**Cave**, **Dungeon** and **House** with the indoor set. The same seed always
gives the same map. The result is an ordinary map to paint on, and Undo brings
back what was there before. A map of 128 x 128 takes a few seconds.

### Maps: files in and out

* **Export program...** writes a program that holds the map and lets a figure
  walk through it. It needs only the PNG of the tile set beside it.
* **Export picture...** writes the whole map as a PNG.
* **Map > Tile set...** takes a PNG of your own; set the size of a tile there.
  A set without a JSON file has single tiles and mixes, but no terrains.
* **Open...** lists your maps first, then those of the game *Three Bunnies*.
  **Save** writes your own copy, and the game takes it from its next start.
* To draw the tiles themselves use **File > Tiles of a set...** in the sprite
  editor.

### Maps: keys

| Key | |
|---|---|
| P R F E | pen, rectangle, fill, eraser |
| I H S O | pick, hand, select, objects |
| W | walk through the map, and back |
| G | the grid |
| 1 to 8 | choose a layer |
| + and - | zoom |
| Arrows | scroll |
| Delete | empties the selection, or deletes the chosen object |
| Ctrl with Z Y S | undo, redo, save |
| Ctrl with X C V | cut, copy, paste |

## Music editor

![The music editor with the example song Night drive](../img/web_music.png)

Writes songs for eight tracks. A song is a row of patterns, a pattern holds 8,
12, 16, 24 or 32 steps for every track. It plays while you change it.

### Music: the first five minutes

1. Open **Examples** and choose *Night drive*. It plays at once. Press **S**
   beside a track to hear only that one, **S** again for all of them.
2. Start your own with **File > New song**, then press **Play pattern**.
3. Press **Grooves** and choose one, such as *House*. The drums are there.
4. Press the number of a track that plays notes, for example the bass. It opens
   below. In the tab **Change** press **Bass line** and one of the numbers.
5. Do the same with **Melody** on another track. Every number is another idea.
6. Press **B** at the top to go to an empty pattern and make a second part.
   **Add B** at the bottom puts it into the song, **Play song** plays the whole.
7. **Save**, and keep the name `song`. The example *Song* plays it.

### Music: steps and notes

* A click in the grid sets a step or clears it. For a melody the tab **Notes**
  shows the pitches: click a note, drag to the right to hold it.
* **Accents** sets how loud each step is, from 10 to 150 percent. Six ready
  shapes, such as *Like a hand*, make a line less stiff.
* **Swing** at the top delays every second step.
* Chords: choose one in the list that says **Single note**, then every click sets
  the whole chord. **Own chord** builds one from half tones. **Key chord** always
  takes the notes that fit the key.
* The key and the scale stand above the notes. **Scale: show** darkens the notes
  outside of it, **Scale: lock** moves what you click onto it.

### Music: change and invent

The tab **Change** works on the open track or on all of them: up and down by a
half tone, a step of the scale or an octave, one step to the left or right,
backwards, and **Double it**, which makes the pattern twice as long.

The right half writes a melody, a bass line or an arpeggio that fits the key and
the chords of the pattern. A number always gives the same idea.

### Music: sounds

Press the name of a track to choose its sound: 13 drum sounds and a whole
**Drum kit** for one track, and basses, keys, pads and leads. The tab **Sound**
shapes it:

| Part | What it does |
|---|---|
| Sine, Tri, Saw, Sqr, Noise | The wave the sound is made of. |
| Attack, Decay, Sustain, Release | How it starts, falls, holds and ends. |
| Cutoff, Resonance, Sweep | The filter, and how it opens at the start of a note. |
| Glide | Slides from one note to the next. |
| Its pitch, Fine, Its share | A second wave beside the first. |
| FM amount, FM ratio | Bends the wave with another, for bells and electric pianos. |
| Unison voices, Detune, Spread | Several voices slightly apart, for a wide sound. |
| Vibrato speed, depth | A trembling pitch. |

Changing a ready sound makes a copy that belongs to the song; **Rename** names
it.

### Music: effects and the mix

The tab **Effects** has pan, reverb, delay, chorus and crush for the open track,
and **Pump on the beat**, which lets it duck on every beat as in house music. On
the right are the room and the echo that all tracks share, and the level of the
whole song. **M** silences a track, **S** lets only this one sound.

### Music: play it yourself

The tab **Piano** plays the open track with the mouse, a finger or the keyboard.
**Record** lets the pattern go round while you play into it; the notes snap to
the steps. **Click** is the metronome.

### Music: files in and out

* **Export program...** writes a program that plays the song without the editor.
* **Export WAV...** writes a sound file, faster than the song plays.
* **Open...** lists your songs first, then those of the game *Three Bunnies*.
  **Save** writes your own copy, and the game plays it from its next start.

### Music: keys

| Key | |
|---|---|
| Space | plays and stops the pattern |
| Enter | plays and stops the song |
| 1 to 9 | choose a pattern |
| A W S E D F T G Y H U J K O L P | the piano |
| Up and Down | the piano an octave higher or lower |
| Ctrl with Z Y S | undo, redo, save |

## Use the files in your own program

The programs below load what the editors saved under the names `sprite`, `map`
and `song`. In the browser they find the files when they run from your folder,
which is where a new program starts.

The examples *Walking figure*, *Scrolling map* and *Song* do the same with more
detail. Their code is a good base for a game.

### A sprite

```basic
' Moves the figure from sprite.png with the arrow keys, Esc ends.
DIM info = JSON.PARSE(TXTREADER$("sprite.json"))
SCREEN 640, 360, "My figure"

DIM hero = SPRITE.LOAD("sprite.png", info{"frame_w"}, info{"frame_h"})
SPRITE.ANIM(hero, "all", info{"steps"} ?? IOTA(info{"frames"}, 0), info{"fps"})
DIM clip = NONE
FOR EACH clip IN info{"clips"} ?? []
    SPRITE.ANIM(hero, clip{"name"}, clip{"steps"}, clip{"fps"}, clip{"loop"})
NEXT clip
SPRITE.PLAY(hero, "all")

DIM x = 300
DO
    DIM way = IIF(GFX.KEYSTATE("Right"), 1, 0) - IIF(GFX.KEYSTATE("Left"), 1, 0)
    IF way <> 0 THEN SPRITE.FLIP(hero, way < 0)
    x = CLAMP(x + way * 3, 0, 640 - info{"frame_w"})
    SPRITE.POS(hero, x, 170)
    SPRITE.UPDATE()

    CLS 40, 60, 90
    SPRITE.DRAW(hero)
    SCREENFLIP
    SLEEP 16
LOOP UNTIL GFX.KEYSTATE("Escape")
GFX.CLOSE
```

`SPRITE.PLAY(hero, "walk")` starts a clip you made under that name. Call it when
the animation changes, not in every frame, or it begins anew each time.

### A map

```basic
' Scrolls over the map from map.json with the arrow keys, Esc ends.
DIM world = JSON.PARSE(TXTREADER$("map.json"))
DIM tw = world{"tile_w"}
DIM th = world{"tile_h"}
SCREEN 640, 360, "My map"

DIM tiles = GFX.LOADIMAGE(world{"tileset"})
DIM layer = NONE
FOR EACH layer IN world{"layers"}
    TILEMAP.CREATE layer{"name"}, tiles, layer{"data"}, tw, th
NEXT layer

DIM cam_x = 0
DIM cam_y = 0
DO
    cam_x = cam_x + 4 * (IIF(GFX.KEYSTATE("Right"), 1, 0) - IIF(GFX.KEYSTATE("Left"), 1, 0))
    cam_y = cam_y + 4 * (IIF(GFX.KEYSTATE("Down"), 1, 0) - IIF(GFX.KEYSTATE("Up"), 1, 0))
    cam_x = CLAMP(cam_x, 0, MAX([0, world{"cols"} * tw - 640]))
    cam_y = CLAMP(cam_y, 0, MAX([0, world{"rows"} * th - 360]))

    CLS 24, 25, 32
    FOR EACH layer IN world{"layers"}
        TILEMAP.DRAW layer{"name"}, cam_x, cam_y
    NEXT layer
    SCREENFLIP
    SLEEP 16
LOOP UNTIL GFX.KEYSTATE("Escape")
GFX.CLOSE
```

Whether a cell stops a figure:

```basic
' TRUE when the cell in column c and row r cannot be entered.
FUNC Blocked(world, c, r)
    DIM layer = NONE
    FOR EACH layer IN world{"layers"}
        DIM t = layer{"data"}[r][c]
        IF t > 0 ANDALSO layer{"name"} = "solid" THEN RETURN TRUE
        IF t > 0 ANDALSO NOT (layer{"above"} ?? FALSE) ANDALSO INDEXOF(world{"solid"}, t) >= 0 THEN RETURN TRUE
    NEXT layer
    RETURN FALSE
ENDFUNC
```

### A song

```basic
' Plays song.json over and over, a key ends it.
DIM song = JSON.PARSE(TXTREADER$("song.json"))
SOUND.INIT
SOUND.MASTER "FIXED", song{"mix"}{"master"}
SOUND.BPM song{"bpm"}
SOUND.SEEK 0
SOUND.AT 0
DIM t = 0
FOR t = 0 TO LEN(song{"tracks"}) - 1
    DIM track = song{"tracks"}[t]
    IF MAP.EXISTS(track, "kit") THEN
        SOUND.KIT t, track{"kit"}
    ELSE
        DIM a = track{"adsr"}
        SOUND.VOICE t, track{"wave"}, a[0], a[1], a[2], a[3]
        SOUND.FILTER t, track{"filter"}[0], track{"filter"}[1]
    ENDIF
    SOUND.GAIN t, track{"volume"}
    SOUND.MUTE t, track{"mute"}
    SOUND.SEQ t, track{"play"}, "VOICE"
NEXT t
SOUND.AT
PRINT "Playing, press a key"
DO WHILE INKEY$() = ""
    SLEEP 20
LOOP
SOUND.RESET
```

This short form plays the notes and the basic sounds. For the effects and the
finer settings take `SUB SetTrack` from the example *Song*, which sets all of
them. The music goes on while your program draws, so the same lines work in
front of a game loop.

## What stands in the files

All of them are JSON and safe to read and write from a program. An editor
ignores fields it does not know.

### sprite.json

The PNG beside it holds the frames side by side.

| Field | |
|---|---|
| `frame_w`, `frame_h` | size of a frame in pixels |
| `frames` | how many there are |
| `fps` | frames a second |
| `palette` | the colours as red, green, blue, alpha; the first is transparent |
| `times`, `steps` | only when frames differ in length: the factor of each frame, and the frames as they play, longer ones several times |
| `clips` | the named animations, each with `name`, `steps`, `fps` and `loop` |
| `layers`, `picture` | the drawing in layers, for the editor only |

### map.json

| Field | |
|---|---|
| `cols`, `rows` | size of the map in tiles |
| `tile_w`, `tile_h` | size of a tile in pixels |
| `tileset` | the PNG, in the same folder |
| `layers` | from the bottom up, each with `name`, `data` (rows of tile numbers), `alpha` and `above` |
| `solid` | tile numbers that stop a figure |
| `anims` | moving tiles: `tiles` shown in turn, `fps` |
| `objects` | each with `kind`, `name`, `x`, `y`, `w`, `h` in pixels and `props` |
| `stamps`, `mixes` | your own, for the editor |

Tiles count from 1, left to right and top to bottom in the PNG; 0 is empty. That
is the form `TILEMAP.CREATE` takes.

### song.json

| Field | |
|---|---|
| `bpm`, `swing` | tempo and swing |
| `bars` | length of the song in bars of 16 steps |
| `mix` | `reverb`, `delay` and the level `master` |
| `tracks` | each with `instrument`, `volume`, `mute`, `fx`, the sound (`kit`, or `wave`, `adsr`, `filter` and `sound`) and `play` |
| `edit` | the patterns as the editor needs them |

`play` is the whole track in the notation of
[`SOUND.SEQ`](../languages.md#live-coding-sequencer).
