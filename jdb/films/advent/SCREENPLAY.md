# Door 24 - screenplay

A film that jdBasic renders live with SCENE. Nothing is built before this
screenplay is agreed.

## In one paragraph

A painted Advent calendar hangs in the dark. Its doors open on the notes of the
music. Door 24 opens last, and the camera flies through it without a cut: the
door is a real hole, and behind it lies a snowed-in Christmas city built from
computer parts. Atomia, in red and green, strolls down Main Street on the beat
of a trance version of a carol, past RAM shop windows and transistor Christmas
trees, through falling 8-bit snowflakes, and arrives under a sign of light
bulbs strung across the street: "Happy Holidays with jdBasic".

**The idea nobody has seen:** one unbroken camera move from a flat painted
picture into a live 3D world that is played, not recorded, with every light of
the city switched by the sequencer that plays the song.

## Numbers

| | |
|---|---|
| Tempo | 138 bpm, 4/4, one bar = 1.739 s |
| Length | 80 bars = 139 s (2:19) |
| Clock | the bar position of the sequencer (`SOUND.CYCLE()`), not the frame number |
| Picture | 1920x1080, 60 fps as the limit, toon materials, outlines, bloom |
| Units | 1 unit = 1 m. Main Street runs along -z, from z = 0 to z = -72, 9 m wide |
| Atomia | 1.55 m tall, walks toward -z, one step every two beats, 0.75 m a step (0.86 m/s) |

## Music

- Carol: **Jingle Bells** (James Lord Pierpont, 1857, public domain), verse and
  chorus, written as notes for the jdBasic sequencer the way the Christmas
  card does it (`jdb/xmas/xmasplay.jdb`, genre "trance"). No recording, no
  sample of anyone's performance.
- Trance voices: a supersaw lead with dotted-eighth delay, an off-beat bass,
  a pad, an arpeggio of the chords, a four-on-the-floor kick, off-beat hats,
  claps, sleigh bells, tubular bells, a noise riser before each drop.
- Sections: intro (1-8), build (9-16), drop 1 (17-24), walk A (25-32),
  walk B (33-40), breakdown (41-48), build 2 (49-56), drop 2 (57-72),
  outro (73-80).

## What the city is

The city is a motherboard seen as a town. Everything is snowed in, hung with
garlands and strings of lights, and every light is driven by the song.

- **Main Street** - a bus of copper traces under a thin layer of snow; the
  traces glow through and pulse toward the sign on every beat.
- **RAM Row** (left side) - memory modules standing on edge are the shop
  fronts. Each chip on a module is a lit shop window with goods behind the
  glass: wrapped parcels, a toy train whose wagons are bytes, glass baubles,
  gingerbread in the shape of chips. Gold contact fingers are the kerb.
- **Capacitor Towers** (right side) - electrolytic capacitors as round towers
  with snow caps and windows; ceramic capacitors and resistors as kiosks and
  benches; resistor colour bands are the awnings.
- **Transistor Square** (z = -36) - Christmas trees made of transistors: three
  legs as the trunk, stacked heat-sink fins as the branches, LEDs as the
  candles. In the middle one great tree, a tower of stacked chips with a star
  LED on top.
- **GPU Carousel** - a graphics card lying flat; its three fans turn as
  Christmas carousels with tiny sleighs on the blades.
- **CPU Cathedral** - the processor in its socket with a heat-sink tower as
  the spire, a clock face showing 24, heat pipes as flying buttresses.
- **Lamp posts** - LEDs on their two legs, alternating red and green.
- **Garlands and strings** - hanging in catenaries across the street every
  6 m; bulbs chase in the rhythm of the hi-hat.
- **Snow** - small 8-bit snowflakes (pixel pictures, four shapes) falling
  everywhere and staying on the ground; snow caps on every roof.
- **Sky** - deep blue-violet, a large moon, far away the edge of the board
  with a row of connector "mountains".

## Atomia today

Red and green instead of black and neon: a red top with a white fur hem and
collar, a green pleated skirt, one red-and-white striped sock and one green
sock, white boots with red rings, a small holly pin, green eyes as always.
The glowing parts (rings, buckle, pin) shine in warm gold. See the open
points for the hair.

She gets a new mood, **stroll**: steps along the street on the beat, hips
swaying, arms swinging loosely, the head nodding on every beat, tails and
skirt following late. The moods she already has are used as they are: wave,
spin, dance, jump.

## Shots

Camera positions are x, y, z in metres; fov in degrees. "Lens" names what is
on besides tone mapping and anti-aliasing.

### Part A - the calendar (bars 1-16, 0:00-0:28)

The calendar is a board 18 m wide and 12 m high that stands at z = +30 and
faces +z; the camera cannot tell its size. Its picture is painted by an image
model (winter landscape, no numbers, no text). The grid of 24 doors, their
numbers and their hinges are real geometry in front of the picture, so each
door is exact. A frame of small bulbs runs around it.

| # | Bars | Camera | What happens | Music | Out |
|---|---|---|---|---|---|
| 1 | 1-4 | at 0, 6, 62 looking at 0, 6, 30; fov 30; pushes in 4 m. Lens: vignette, grain | Black. The bulbs of the frame come on one after the other and show the calendar. A few flakes fall in front of it. | Pad and sleigh bells, no kick | continuous |
| 2 | 5-8 | glides close along the doors from top left to bottom right, 3 m in front, tilted 8 degrees; fov 38. Lens: depth of field | Doors 1 to 23 swing open, one on every eighth note of the arpeggio. Behind each a small lit niche with one 8-bit pixel object (a chip, a bauble, a candle, a star ...). | Arpeggio enters, bass on the off-beat | continuous |
| 3 | 9-12 | settles in front of door 24 (bottom centre, 3 m wide), at 0, 2.4, 40 looking at 0, 2.4, 30; fov 34 | Door 24 is still shut. Light leaks from its edges and pulses with the kick that fades in. The door trembles on the snare roll. | Kick fades in, snare roll, riser | continuous |
| 4 | 13-16 | pushes from z = 40 to z = 31, accelerating; fov opens from 34 to 60 | Both wings of door 24 swing outward. Behind them, far below, the lit city. Snow blows out of the door toward the camera. On the last beat the camera is in the doorway. | Riser to the top, one bar of silence under a held chord | no cut: straight into shot 5 |

### Part B - arrival (bars 17-24, 0:28-0:42)

| # | Bars | Camera | What happens | Music | Out |
|---|---|---|---|---|---|
| 5 | 17-20 | flies from the door at 0, 22, 28 in a wide curve over the city to 14, 16, -30, looking at the CPU Cathedral; fov 60 narrowing to 45. Lens: bloom | Drop. The whole city switches on in one wave from the door to the horizon: street traces, windows, strings, trees. The fans of the GPU Carousel start to turn. | Drop 1: full kick, lead plays the chorus | continuous |
| 6 | 21-24 | cranes down from 14, 16, -30 to 0, 1.3, -8 behind Atomia, turning toward -z; fov 45 to 36 | We come down into Main Street and find Atomia from behind, small in the wide street, walking away from us. The camera catches up until she fills a third of the height. | Chorus, second half | cut on bar 25 |

### Part C - the stroll (bars 25-56, 0:42-1:37)

| # | Bars | Camera | What happens | Music | Out |
|---|---|---|---|---|---|
| 7 | 25-32 | in front of her, moving backwards at her speed, 3.2 m away at hip height 0.9 rising to 1.2; looks at her chest; fov 32. Lens: bloom, light depth of field | Full figure from the front. She strolls on the beat, smiling, looks left and right at the lights; the strings above her chase. Flakes land on her hair. | Verse, lead an octave lower, kick and bass | cut |
| 8 | 33-36 | side tracking shot from the right side of the street, 5 m away, at 1.1, parallel to her; fov 28 | Profile, walking past RAM Row. The shop windows slide by behind her, each lighting up as she passes it. | Verse, arpeggio opens its filter | continuous |
| 9 | 37-40 | from inside a shop window looking out through the goods at her; at -4.2, 1.0, z of the window; fov 40. Lens: strong depth of field, focus on her face | She stops, leans toward the glass, eyes wide, mouth open in an "oh", breath as a small cloud. The toy train of bytes runs through the foreground. On bar 40 she laughs and walks on. | Half the drums drop out for two bars, bells play the tune | cut |
| 10 | 41-44 | low, at 0.4 m, slow orbit of 90 degrees around her at 2.6 m; looks up at her and the great tree behind; fov 30. Lens: bloom, depth of field | Transistor Square. Breakdown. She stops under the great tree, spreads her arms and turns once (spin), skirt and tails flying; the tree's LEDs run upward to the star. | Breakdown: no kick, pad and bells, the tune slow | continuous |
| 11 | 45-48 | close-up of her face, 0.7 m away, slightly from above; fov 24. Lens: strong depth of field, grain | One 8-bit flake drifts down and lands on her nose. She squints at it, then blinks and laughs. The star of the great tree is a soft disc of light behind her. | Breakdown, the lead returns quietly | cut |
| 12 | 49-52 | behind her, low at 0.6 m, 3 m back, looking down the street toward the sign that is still dark; fov 40 | Back view. She walks on, now with the dance arms. The street traces run ahead of her toward the horizon on every beat; lamp posts flick red, green, red, green. | Build 2: kick returns, snare on every beat | continuous |
| 13 | 53-56 | crane rising behind and above her from 0.6 to 7 m, tilting down to keep her in the lower third; fov 40 to 50 | The GPU Carousel on the left and the CPU Cathedral on the right come into view, the clock hand jumps to 24. The dark sign is now readable as a shape across the street. | Snare roll doubling, riser, one beat of silence | cut on the drop |

### Part D - the sign (bars 57-72, 1:37-2:05)

The sign hangs at z = -66 between two capacitor towers, 5.5 m above the
street: letters of light bulbs on a frame, holly and fir branches at the
ends, two bells in the middle, a string of bulbs around it.

| # | Bars | Camera | What happens | Music | Out |
|---|---|---|---|---|---|
| 14 | 57-60 | frontal on the sign from the street, at 0, 2.2, -52 looking up at 0, 5.5, -66; fov 38. Lens: bloom | Drop 2. The sign lights up word by word on the four bars: "Happy" "Holidays" "with" "jdBasic". Fireworks of sparks behind it on every bar. | Drop 2: full arrangement, chorus | continuous |
| 15 | 61-64 | from under the sign looking back up the street at her, at 0, 4.8, -64 looking at her; fov 34, slow push toward her | She arrives dancing, sees the sign, jumps with both arms up (jump), lands, and waves at us (wave) with her eyes shut in joy. | Chorus | continuous |
| 16 | 65-72 | wide: from 6, 2.0, -50 rising to 0, 9, -40 and pulling back; the sign, her under it and the whole lit street in one picture; fov 42 to 55 | The sign blinks and chases in patterns of two bars: every second bulb, a wave, all on. All lights of the city pulse with the kick. The snow falls thicker. She keeps dancing under the sign. | Chorus again, a second voice a third above | continuous |

### Part E - back out (bars 73-80, 2:05-2:19)

| # | Bars | Camera | What happens | Music | Out |
|---|---|---|---|---|---|
| 17 | 73-76 | flies backwards and up, the whole length of the street, out through door 24; fov 55 to 34 | The city gets small. We leave through the doorway; she is a dot under the glowing sign. | Outro: drums leave, pad and bells | continuous |
| 18 | 77-80 | in front of the calendar as in shot 1, at 0, 6, 60; fov 30 | Door 24 stays open and glows, snow drifts out of it. The bulbs of the frame go out one by one until only the door is lit. Last chord. | Last chord with long reverb | ends |

## Interaction

- In part A a click on a door opens it ahead of the music (it stays open).
- SPACE: a burst of fireworks on the next beat; in part C she also waves at
  the camera for one bar.
- H halftone, G grain: the drawn look on and off, as in the live probe.
- The film runs through without any key being pressed.

## What has to be built for it

- **Calendar picture** (image model through the API key in the environment,
  the key never leaves the script; the prompt holds no names): the winter
  picture of the calendar, landscape, no numbers and no text. Also from the
  model: the moon and sky backdrop. Whether the endpoint takes a landscape
  size has to be tried first.
- **Pixel pictures** made in jdBasic: four 8-bit snowflakes, 23 door objects.
- **City kit**: about 25 kinds of parts as instanced meshes with snow caps,
  laid out along the street by a plan; garlands and strings as catenaries of
  instanced bulbs.
- **Music**: the song as a score with named sections; the picture reads bars
  and sections from it.
- **Atomia**: a palette for her outfit (her colours are fixed in the code
  today), and the stroll. The legs are solved only from the front today, so
  the stroll needs a leg solve with a stride along the street. This is the
  largest piece of figure work.
- **Sign**: letters of bulbs from the outlines of a font, each bulb a light
  the song can switch.

Not needed: drawing into a texture. Door 24 is a real opening and the city
really stands behind the calendar.

Not yet known and to be tried before they are relied on: glass in the shop
windows (a transparent material in front of lit goods), her breath cloud, and
how she holds up in profile and from behind while walking. Her profile and
back view have so far only been seen standing.

## Order of work, once this is agreed

1. Music and the bar timeline (everything else hangs on it).
2. In parallel: calendar and its doors; city kit and street plan; Atomia's
   palette and stroll; sign and fireworks.
3. Camera and shots along the timeline, stills of every shot.
4. Budget: fill what 60 fps leaves free.
5. The first live run is announced.

## Open points

1. **Carol.** Jingle Bells is proposed: it is in 4/4 and takes a trance beat
   well. The other two tunes of the card are in 3/4 and 6/8.
2. **Hair.** Proposed: a deep Christmas red with light tips in place of the
   pink, since pink beside red and green looks restless. The alternative is to
   keep the pink as her mark and change only the outfit.
3. **Sign.** Proposed wording: "Happy Holidays with jdBasic".
4. **Length.** 2:19 as written. Shorter is possible by taking shots 8 and 12
   out (1:51).
