# Music and sounds of the Three Bunnies

Everything here is made by jdBasic from descriptions; there are no recordings.
Run the programs from the repository root with `lib` and
`wasm/programs/bunnies` in `JDBASIC_PATH`.

| To do | Program |
|---|---|
| change a score | `gen_songs_<name>.jdb`, then `gen_songs.jdb [quick] <id>` |
| change a sound | `data_sounds.json`, then `gen_samples.jdb` |
| listen | `listen_music.jdb <id>`, also `grey <song>`, `sounds`, `loops`, `voices`, `songs` |
| write a song or sounds into a WAV file without playing them | `gen_songs_wav.jdb <file> <song> <seconds> [track ...]`, `gen_songs_wav.jdb <file> sounds <id> ...` |
| see a song (harmony, clashes, leaps, note roll) | `gen_songs_look.jdb <id> roll energy`, `gen_songs_bands.jdb <id>` |
| check | `check_music.jdb [songs / levels / sounds]` |

A `song_*.json` opens in the music editor and can be saved there. Running
`gen_songs.jdb` afterwards writes over such a change.

## Rules a song keeps to

- Track 0 is the drum kit, 1 the bass, 2 the chords, 3 the lead, 4 the second
  voice, 5 the arpeggio, 6 the pad, 7 the counter-voice. Tracks 2 and 5 carry the
  grey form alone.
- The game uses volume, pan, echo, reverb and chorus of a track. It leaves out
  `pump`, because the drums of a grey song are silent.
- The game sets one fixed output level; loudness is balanced in the score's
  `lufs` when `gen_songs.jdb` runs without `quick`.
- Short pieces stand in C and are moved into the key of the running song.

## Motifs

| Who | Degrees | In C | Heard as |
|---|---|---|---|
| Vally | 1 2 3 1 5 | c d e c g | a rise with a leap |
| Moehrchen | 5 5 5 #4 5 1 3 | g g g f# g c e | a dry count with a chromatic neighbour |
| Hasi | 3 1 7 6 5 | e c' b a g | a leap of a sixth that walks down |
| Baron Zero | 1 5 b2 1 | c g db c | a fifth, then the wrong note |
| The Grey Owl | 5 5 5 b6 5 b3 2 | g g g ab g eb d | a long call, three short ones, a fall that stops one step before the key note |

The hidden melody of the scarecrow is 1 2 2 4 on the flutes `note1` to `note4`,
which are degrees 5 1 2 3 of the song: over the day song it sings d g g b.

## Songs

| Id | Key | Tempo | Length | Form (numbers are patterns) |
|---|---|---|---|---|
| title | D major | 92 | 89 s | intro 0, tune 1 2 1 3, Moehrchen 4 4, Hasi 5 6, together 8 2 8 9, Baron 7, turn 10, together 8 9 |
| vale_day | G major, swing 0.14 | 104 | 106 s | intro 0, A 1 2 1 3, B 4 5 4 6, C 7 8 7 11, break 9, A varied 10 2 10 3, B 4 5 4 6, turn 11 |
| vale_night | G major | 66 | 95 s | intro 0, A 1 2 3 4, C 5 6 5 6, shadow 7, A in the clarinet 8 2 3 4, link 9 |
| rooms | C major, swing 0.22 | 108 | 89 s | intro 0, A 1 2 1 3, B 4 5 4 6, count 7, A with counterpoint 8 9 8 3, cellar 10, B 4 6, A 8 3, turn 11 |
| battle | E minor, 12 steps a bar | 118 | 85 s | intro 0, A 1 2 1 3, B 4 5 4 6, A varied 10 2 10 3, bridge 7 8 9 7 8 9, stop 11, B 4 5 4 6, A varied 10 2 10 3 |
| king | C harmonic minor | 104 | 102 s | fanfare 0, march 1 2 1 3, trio 4 5 4 5, stairs 6, motif 11, second phase 7 8 7 3, Vally 9, hush 10, 7 8 9, stairs 6, motif 11 |
| wood | E minor, 12 steps a bar | 62 | 105 s | intro 0, A 1 2 3, Vally 4, A 5, glow 6 7, count 8 9, shadow 10, A 1 2 3 5, glow 6 7, link 11 |
| wood_library | E minor | 60 | 88 s | clock 0, owl 1 2, shelves 3 4 5, heart 6, owl in the celesta 7 2, a glow 8, link 9 |
| wood_fight | B minor, swing 0.2 | 122 | 91 s | intro 0, A 1 2 1 3, B 4 5 4 5, count 6 7, shadow 8, A varied 9 2 9 3, B 4 5 4 5, count 6 7, stop 10 |
| owl | E minor | 126 | 46 s + 53 s | part one: call 0, stalk 1 2 1 2, heroines 3 4, stalk 1 2, heroines 3 4, the head turns 5; part two: storm 6 7 6 7, exchanged 8 9, together 10 7, storm 6 7, exchanged 8 9, together 10, stop 11 |
| j_level | C major | 126 | 2.9 s | once |
| j_find | C major | 112 | 2.1 s | once |
| j_rest | C major | 76 | 6.3 s | once |
| j_down | C minor | 80 | 6.0 s | once |
| j_win | C major | 126 | 7.6 s | once |
| j_wood_saved | C major | 124 | 7.7 s | once |
| j_choir | C major | 124 | 6.8 s | once, the bass is missing |
| j_choir_bass | C major | 124 | 6.8 s | once, the same with the bass |

Motifs in letters:

- title: tune d5 e5 f#5 d5 a5 / g5 f#5 e5 d5 e5; Moehrchen d5 d5 d5 c#5 d5; Hasi
  f#4 d5 c#5 b4 a4; Baron d4 a4 eb4 d4.
- vale_day: theme b4 a4 g4 d5; Vally c5 d5 e5 c5 g5; Hasi b4 g5 f#5 e5 d5;
  Moehrchen d5 d5 d5 c#5 d5 g5 b5.
- vale_night: the theme at half speed; Hasi b4 g5 f#5 e5; the Baron asleep e4 b4
  f4 e4.
- rooms: Moehrchen g4 g4 g4 f#4 g4 c5 e5; Hasi e4 c5 b4 a4 g4; the Baron in the
  cellar c5 g4 db5 b4.
- battle: Vally in minor e5 f#5 g5 e5 b5, in major g5 a5 b5 g5 d6; Hasi c5 a5 g5;
  Baron e4 b4 f4 e4.
- king: Baron c g db c; Vally answers c5 d5 eb5 c5 g5.
- wood: owl b3 b3 b3 c4 b3 g3 f#3; Vally g4 a4 b4 g4 d5; Hasi g#3 e4 d#4 c#4 b3;
  Moehrchen b4 b4 b4 a#4 b4 e5 g5; Baron e3 b3 f3 e3.
- wood_library: owl as in the wood; Moehrchen b4 b4 b4 a#4 b4 e5 g5; Hasi g4 e5 d5
  c5 b4; Vally on tiptoe g4 a4 b4 g4 and the celesta's d5; Baron e3 b3 f3 e3.
- wood_fight: Vally in minor b4 c#5 d5 b4 f#5, in major d5 e5 f#5 d5 a5; Hasi f#4 d5
  c#5 b4 a4; Moehrchen f#5 f#5 f#5 f5 f#5 b4 d5; Baron b3 f#4 c4 b3.
- owl: owl b3 b3 b3 c4 b3 g4 f#4; Vally e5 f#5 g5 e5 b5; Hasi b4 g5 f#5 e5 d5;
  Moehrchen b5 b5 b5 a#5 b5.
- j_wood_saved: g3 g3 g3 a3 g3 e3 d3 c3, the owl's motif to its end.

## Whisper Wood

In `wood` the first 35 seconds (places 0 to 5 of the order) are worked out most,
the rest stands in a simpler form. Written in `gen_songs_wood.jdb`.

The note b stays through all twelve patterns and is a tone of every chord. What
moves is the bass and what lies between: Em9, Am, C, F with a sharp fourth, G,
F# half diminished, B7. The glow turns to E major and keeps the b.

**Track 7 is the choir of frogs.** It is written in the glow (6 7) and the count
(8 9), first at 35 seconds. Until its quest is done the game asks for
`TRACKS([0, 1, 2, 3, 4, 5, 6])`, afterwards for `TRACKS([])`. With `[]` from the
start the frogs are heard at once. Three voices sing off the beat, the low note
on the beat is the fourth voice, the morel that snores.

| # | Touch |
|---|---|
| 1 | The owl cannot sleep: her motif stops on the second step and never reaches e. Only `j_wood_saved` takes the last step |
| 2 | One note stays, and it is also the top of every plucked chord in A, so the grey form keeps it |
| 3 | The plucked chord a e b does not change between F and F# half diminished; only the bass tells which it is |
| 4 | F, the step of the Baron's wrong note, lies under the second line of the owl |
| 5 | The mushrooms answer the owl's three short notes, after the second line with a tone that leads astray |
| 6 | A twig snaps, everything stops, Vally's rise comes 4 LUFS louder than what was before, with a stamp and a clap |
| 7 | Then the wood is 10 LUFS softer: the staying note, two blinks of the glass, and the owl's falling third, "uh-uh" |
| 8 | After that the concertina tries to hum along very softly |
| 9 | In the next line the glass follows the owl as a canon, half a bar later: a true echo |
| 10 | Two soft kicks close together are the owl's heart; in the shadow it beats twice as often |
| 11 | Hasi's leap opens the glow, and in E major it ends on the staying note |
| 12 | Moehrchen's count is on the staying note as well; the wood repeats it with a wrong end, then with the right one, and she ticks it off |
| 13 | In the shadow the clarinet plays the Baron's motif |
| 14 | At the end the owl's call gets slower and nearly falls asleep, then the song begins again |

The new sounds:

- `rain` and `storm` are loops for `AMBIENT`. Drops (`drip`), gusts, creaks and
  far thunder (`thunder_far`) come beside them by themselves.
- `whistle_storm` whistles Vally's motif in the key of the song; the wind answers.
- `glow_on` climbs the scale when caps light up within 2.5 seconds of each other.
- `whisper` is dry, a false whisper; `whisper_true` has room and an echo of three.
- `thunder` comes without a delay; the game waits after its flash.

### The owl's two parts

| Part | Places of the order | Cycles of the sequencer | Patterns |
|---|---|---|---|
| one, on the branch | 0 to 11 | 0 to 23 | 0 to 5 |
| two, lights out and the storm of whispers | 12 to 25 | 24 to 51 | 6 to 11 |

Each part begins and ends with a cycle and leads back into its own beginning.
The game asks for a part by its number, `SONG("owl:1")` and `SONG("owl:2")`;
`SONG("owl")` plays both one after the other. The bounds stand in the list `parts`
of `data_sounds.json`. The change falls on the next cycle, at most 1.9 s later.

### Touches in the other pieces

| Piece | Touch |
|---|---|
| wood_library | the clock ticks once a second; b stays as in the wood |
| wood_library | each shelf holds the motif of a heroine, Moehrchen's is answered correctly |
| wood_library | Vally goes on tiptoe and leaves out her last note; a book falls, the clock stops, and the celesta puts the note in |
| wood_library | in the middle the clock is silent and the owl's heart is heard, with the Baron's motif |
| wood_fight | a walking bass and claps on two and four: a fight that sneaks |
| wood_fight | Vally's rise creeps in the clarinet and is shouted by the concertina in part B, in D major |
| wood_fight | Moehrchen's count is answered wrong, then the count comes again and the pencil ticks |
| owl | the owl calls high, then stalks low with the same motif |
| owl | her head turns: the celesta goes once round all twelve tones while the band holds its breath |
| owl | part two has the owl's motif in the bass and twice as many drums |
| owl | the motifs change their instruments, as the names in the menu change their places |
| owl | at the end of part two Vally's rise lies over the owl's motif, and both fit |
| j_wood_saved | the glass runs up faster and faster, sounds fly by as birds, and the owl's motif reaches the key note |
| j_choir | the cantor taps where the bass is missing, the smallest frog ends on a question |
| j_choir_bass | the same notes, now the snoring bass stands on the beat and leads to the last chord |

Sounds of chapter 2 beside those of the weather: `flutter`, `cook`, `cook_done`,
`owl_call` (the first notes of her motif, in the key of the song), `owl_roar`,
`shark_fin` (two low notes a semitone apart, then the swish), `shark_bite`, `wake`,
`giggle`, `shop_night` (three knocks, a creak, a dark bell), `snore`. The owl
speaks on the steps of her own motif, Quabbel sings a chord.

## Shell Bay

Written in `gen_songs_bay.jdb` (harbour, tavern, short pieces) and
`gen_songs_toni.jdb` (both fights). None of the songs is in `early`: they are read
when they are first asked for.

| Id | Key | Tempo | Length | Form (numbers are patterns) |
|---|---|---|---|---|
| bay | A mixolydian, 12 steps a bar | 132 | 71 s | harbour 0 1 0 2 3 4 0 1 0 2 4 5, line one 6 7, line two 8 7, line three 9 7, line four 10 11, tune 0 1 0 2, line four 10 11 |
| bay_tavern | A mixolydian, 12 steps a bar | 100 | 72 s | door 0, tune 1 2 3 4, forgotten 5 6, glasses 7, Hasi 8, tune 1 2 3 4, cheers 9, forgotten 5 6, glasses 7, Hasi 8, late 10, last round 11 |
| bay_fight | D dorian, 12 steps a bar | 142 | 66 s | intro 0, A 1 2 1 3, B 4 5 4 6, sideways 7 8, count 9, A 1 2 1 3, B 4 5 4 6, Hasi 10, sideways 7 8, count 9, Hasi 10, stop 11 |
| toni | G minor, part three in B flat | 126 | 3 x 30 s | crab 0 1 0 2 0 1 3 2, Toni 4 5 4 6 7 5 4 6, flood 8 9 8 10 8 9 10 11 |
| j_bay_saved | C major | 124 | 7.7 s | the wave, Vally's rise, the end of the shanty |
| j_licence | C major | 124 | 2.9 s | Moehrchen's count, a boatswain's whistle, the stamp |

### Parts of `bay` and `toni`

The bounds stand in the list `parts` of `data_sounds.json`. All parts of `bay`
begin at place 0, each is longer than the one before. They are made of whole
phrases of three cycles, so a change of part stays in the bar.

| Ask for | Places | What is heard |
|---|---|---|
| `bay:1` | 0 to 11 | the harbour, no shanty |
| `bay:2` | 0 to 13 | and one line with the answer of the crew |
| `bay:3` | 0 to 15 | and two lines |
| `bay:4` | 0 to 17 | and three lines |
| `bay:5` | 0 to 25 | the full shanty, the fourth line and the end with the band; the same as `bay` |
| `toni:1` | 0 to 7 | the crab alone |
| `toni:2` | 8 to 15 | Toni climbs on |
| `toni:3` | 16 to 23 | the flood |

| `TRACKS` over `bay` | What is heard |
|---|---|
| `[0, 1, 2, 3, 4, 5, 7]` | the sea stands still, until `flag.bay_saved` |
| `[]` | everything, with the waves of track 6 |
| `[2, 5]` | the grey form |

### The shanty

A call of two bars and an answer of two. Every call lies over A, the answer over D
and Em7, the last one over D, E7sus4 and home to A. So the calls can also be sung
over each other.

| Line | Call | Answer |
|---|---|---|
| one | a3 b3 c#4 a3 e4 e4 (Vally's rise) | f#4 e4 d4 f#4 e4, open |
| two | c#4 d4 e4 c#4 a4 g4 | the same |
| three | a4 g4 e4 c#4 e4 c#4 a3 c#4 | the same |
| four | line one, the fiddle an octave above, the whole band | f#4 e4 d4 b3 a3, home |

### Motifs and touches

| Piece | Touch |
|---|---|
| bay | tune e5 f#5 e5 c#5 d5; Moehrchen e4 e4 e4 d#4 e4 a4 c#5; Hasi c#5 a5 g5 f#5 e5 |
| bay | Kraki has a motif of eight notes for eight arms: c#6 e6 c#6 e6 f#6 e6 c#6 a5, in the mandolin at the end of the tune; the sound `bubbles` and her voice have the same |
| bay | a big wave and a small one in turn; for the biggest the band holds still |
| bay_tavern | the tune an octave lower; Moehrchen counts on the glasses |
| bay_tavern | a guest begins the shanty twice and forgets how it goes on |
| bay_fight | in the bridge the bass steps a semitone to the left and to the right, as a crab does |
| toni | part one: the same sideways bass, two claws snap |
| toni | part two: Toni's motif g c d eb, eb d c g reads the same from both ends, and so do its chords Gm Cm, Cm Gm: his books balance. Then Moehrchen finds the mistake |
| toni | part three: no sea before, now the sea on track 6, B flat major, and Hasi's leap d5 bb5 a5 g5 f5 as the tune; Toni's motif breaks off |

Loops: `surf_low` (far out), `surf_high` (a breaker on the quay), `rigging` (ropes
that tap on masts). Sounds: `tide_bell gull bubbles hug fib_whistle splash_boat
hull wave_in crab_click net_throw cage_open beer stamp_paper`. Kraki's voice
bubbles upwards; the other persons of the bay have voices made from their names.

## The Audit Vaults

Written in `gen_songs_vault.jdb`. The song is not in `early`: it is read when it
is first asked for.

| Id | Key | Tempo | Length | Form (numbers are patterns) |
|---|---|---|---|---|
| vault | F dorian | 96 | 70 s | tune 0 1, deeper 2, tune varied 3, Moehrchen counts 4, link 5, carts 6 7 6 8, tune below 9 1, ledgers 10, turn 11 |

### Motifs and touches

| Piece | Touch |
|---|---|
| vault | tune c5 ab4 bb4 c5 f5 d5; Moehrchen on the wooden bars c6 c6 c6 b5 c6 f6 ab6 |
| vault | the beads of an abacus tick on track 0 in place of drums; a second row of beads with a pitch is on track 7 |
| vault | the harp plucks the chords after the beat and the dark strings break them, so the grey form has no rest of its own |
| vault | carts: the bass runs in eighths over B flat, the harp moves onto the beat, the strings play every eighth |
| vault | tune below: the plucked voice has the tune an octave lower and the mandolin answers above it |
| vault | ledgers: D half diminished, a held bass, every second bead; the tune breaks off and Moehrchen counts without the leap at the end |
| vault | turn: the mandolin climbs c5 d5 eb5 d5 into the first note of the tune, the beads fill the last beat |

### The other songs of the chapter

Written in `gen_songs_sea.jdb` (both forms of the crossing), `gen_songs_vault.jdb`
(archive, cart) and `gen_songs_golem.jdb` (both fights). The instruments
`Harpsichord` and `Pages` (a band of noise that swells and stops, a page being
turned) stand in `gen_songs_sounds.jdb`.

| Id | Key | Tempo | Length | Form (numbers are patterns) |
|---|---|---|---|---|
| sea | A mixolydian, 12 steps a bar | 120 | 66 s | open water 0, line one 1 2, line two 3 2, line three 4 2, line four 5 6, harbour 8 9, open water 0, whistle 7 2, three calls 10 2, line three 4 2, line four 5 6, harbour 8, turn 11 |
| sea_storm | A mixolydian, 12 steps a bar | 144 | 65 s | wind 0, line one 1 2, line two 3 2, line three 4 2, line four 5 6, whistle 7 2, three calls 10 2, harbour 8 9, turn 11, lines one to four 1 2 3 2 4 2 5 6, three calls 10, turn 11 |
| archive | C minor with the leading tone | 66 | 80 s | shelves 0, tune 1 2, sequence 3 4, Moehrchen reads 5, tune 1, a form that needs a form 6, dust in the light 7, the oldest book 8, turn 9 |
| cart | F dorian | 96 | 70 s | tune 0, deeper 1, switch 2, downhill 3, tune 0, tune below 4, Moehrchen holds on 5, downhill 3, curve 6, tunnel 7, tune varied 8, deeper 1, switch 2, points 9 |
| vault_fight | F dorian | 138 | 77 s | intro 0, A 1 2 1 3, B 4 5 4 6, rails 7 8, count 9, Hasi 10, A 1 2 1 3, B 4 5 4 6, stop 11 |
| golem | F minor, the last stretch in A flat | 132 | 29 s + 29 s + 15 s + 29 s | sheets 0 1 0 2 0 1 0 2, the sum 3 4 3 5 3 4 6 5, buried 7 8 7 8, out of the paper 9 10 9 11 9 10 9 11 |

`sea` and `sea_storm` are one score, built by one function: tracks 3, 4 and 7
hold the same notes in both, the storm changes tempo, drums, bass, the rhythm of
the accordion, the plucked instrument and the sea of track 6. Track 7 sings the
four lines of the shanty as `bay` does, note for note. A map names the storm as a
second song with a condition, the way `map_bay` names the parts of `bay` in its
list `songs`: `map_sea` plays `sea_storm` from the first buoy that is passed
until the fourth, and `sea` before and after. `sea` is also the song of the
ship's own room, `archive` that of the three places of the archive.

`cart` has the tempo, the key and the band of `vault`. A ride lasts 3 to 10
seconds, a bar 2.5 seconds, and the first bar is the tune. Measured from `vault`
at eight places of a bar, the change took 0.5 to 2.7 seconds as the lists stand
and 0.5 to 1.0 seconds with `cart` in the list `urgent` of `data_sounds.json`.
That list holds `vault_fight` and `golem`, not `cart`. `map_vault` names the
song in `data_world.json` as `"cart_song": ["cart", 14]`: a ride over 14 cells
or more plays it, and the song of the place comes back at the buffer.

`vault_fight` is the battle song of `map_fight_vault` and `map_fight_archive`
(`songs` in `data_battle.json`).

### Stretches of `golem`

The song is not cut by itself: the bounds stand in the list `parts` of
`data_sounds.json`, as those of `owl` and `toni` do. Each stretch begins and ends
with a cycle and leads back into its own beginning.

| Places | Cycles | Patterns | What is heard |
|---|---|---|---|
| 0 to 7 | 0 to 15 | 0 to 2 | sheets: the march of the Golem; in every second pattern notes of its tune are torn off and sound high above, then they fly back in a run |
| 8 to 15 | 16 to 31 | 3 to 6 | the sum: the wooden bars read out lines, the third ends on g flat; Moehrchen's count answers and Vally's rise follows it |
| 16 to 19 | 32 to 39 | 7 and 8 | buried: a held chord, a soft shaker and Moehrchen's count on the wooden bars, alone |
| 20 to 27 | 40 to 55 | 9 to 11 | out of the paper: A flat major, Hasi's leap in the violin, Vally's rise in the trumpet, Moehrchen's count in major |

The list holds three parts, `[[0, 7], [8, 15], [16, 27]]`, one for each part of
the battle: `data_battle.json` asks for `golem:1` at the start, `golem:2` and
`golem:3` with the phases. The third part holds the buried stretch and the
return in one round of 44 seconds. Cut as `[[0, 7], [8, 15], [16, 19], [20, 27]]`
the buried stretch would go round by itself, with a fourth part to ask for on
the turn Hasi breaks out; such a change falls on a cycle and took 0.6 to 2.1
seconds when measured at eight places.

### Motifs and touches of these songs

| Piece | Touch |
|---|---|
| sea | the accordion holds its chords, a harp rolls up and down in every bar, the whistle has the upper voice and the fiddle the lower one |
| sea | the fiddle plays the tune of the harbour once in each round (patterns 8 and 9) |
| sea | pattern 10: the voice sings line two, the fiddle line one and the whistle line three at once; pattern 7: whistle and fiddle call, the crew answers |
| sea_storm | the bass runs in eighths, the accordion strikes, toms roll, the sea of track 6 breaks in every bar |
| archive | three harpsichords: track 2 the left hand in eighths, track 3 the tune g4 ab4 g4 eb5 d5 c5, track 5 the upper manual |
| archive | a page is turned on track 7 at the end of every second pattern, a quill scratches on track 0 |
| archive | Moehrchen reads on the upper manual: g5 g5 g5 f#5 g5 c6 eb6 |
| archive | a form that needs a form: the low string follows the tune half a bar later |
| archive | the oldest book: the bass plays the Baron's c3 g2 db3 c3 over A flat and D flat |
| archive | the turn begins with c5 ab4 c5 f5, the first notes of the tune of the mine |
| cart | the tune of the mine in one bar: c5 ab4 bb4 c5 f5 d5 c5 bb4; the wheels knock in threes on the rim against the beads in fours |
| cart | the dark strings of track 5 have the tune an octave lower in patterns 0 and 8, so the grey form keeps it |
| vault_fight | the tune of the mine over a drum kit, the beads go on between the drums; Vally's rise ab4 bb4 c5 ab4 eb5 in the trumpet over the carts |
| vault_fight | the bridge runs on rails: wheels on the rim, the head of the tune, then Moehrchen's count on the wooden bars |
| golem | the tune of the Golem f4 c5 ab4 g4 f4, gb4 db5 c5 bb4 c5: its f, c and g flat are the Baron's fifth and wrong note |
| golem | the harpsichord of the archive plays the chords |

Loops: `cart_roll` (wheels on the rails, while a cart rides), `drip` (the cave
of `map_vault`; single drops with an echo, `drip_cave`, come beside it by
themselves). The loop `drip` and the sound `drip` are two entries of
`data_sounds.json`: the sound is the drop of the rain and lies in the first
bank, the loop lies in the bank of this chapter. Sounds: `cart_stop` (the cart
at its buffer), `lever`, `seal_break` (a seal that its invoice opens),
`lamp_catch` (a lamp is lit, in the key of the song), `storm_gust` (the ship
comes into a gust), `stamp` (torn sheets are stamped in battle), `paper_1
paper_2 paper_3`, each longer than the one before: `paper_2` when sheets fly
back in battle, `paper_3` in the scene in which the Golem is met. The eight
persons of the vaults have voices made from their names.

## Plan, section 6: Music

| # | Asked for | State |
|---|---|---|
| 1 | own song for each area | done for level 1: vale by day, vale by night, rooms |
| 2 | motif for each heroine, met again in all songs | Vally in all but rooms and night, Hasi in all but king, Moehrchen in title, day and rooms |
| 3 | grey form with two tracks | done: `TRACKS([2, 5])`, a track comes back with a fade |
| 4 | battle form without a break | done: the battle song takes over on the next beat, no silence between |
| 5 | night form | done: the day theme at half speed as its own song |
| 6 | change on the bar | done; battle and king change on the beat (`urgent`) |
| 7 | quieter while speaking | done: `DUCK` |
| 8 | filter behind doors and under water | open: needs a call in the contract |
| 9 | parts A, B, C and a bridge | done: day has A, B, C and a break, battle A, B and a bridge |
| 10 | fills before each part | done in the four songs with drums throughout |
| 11 | short pieces for level, find, rest, defeat | done, and one for the victory |
| 12 | second part of a boss from phase two | written for the owl; the module needs a call for it, see below |

More details of the music:

1. Short pieces are transposed into the key of the song and sit on its beat.
2. The song goes down under a short piece and comes back by itself.
3. The Baron's wrong note is hidden in the cellar part of the rooms.
4. The bass walks between the chords in place of repeating the root.
5. The returns of A are varied in the lead, the comping and the arpeggio.
6. The hush of the king leaves a held bass, an arpeggio and a shaker.
7. Vally's rise answers the king inside his own song.
8. The battle has three groups of four steps, unlike all other songs.
9. The rooms count one, one two, one two three in the break.
10. Each song has its own room: echo and reverb are set for each.
11. Own instruments: concertina, fiddle, mandolin, tin whistle, ocarina,
    clarinet, bassoon, tuba and more, in `gen_songs_sounds.jdb`.
12. The last bar leads back into the first; the check listens across the seam.
13. The grey form was rendered for each song: it never rests for longer than
    half a second.

## Plan, section 6: Sounds

| # | Asked for | State |
|---|---|---|
| 1 | steps by ground | done: grass, path, wood, stone, water, three of each |
| 2 | wind, brook, birds, crickets by place and hour | done; the game decides place and hour |
| 3 | places come from left or right | done: `AMBIENT` takes a side and follows it |
| 4 | three kinds of each hit | done: `hit1` to `hit3`, three variants of each |
| 5 | menu tones in the key of the song | done: every sound with `"key": 1` |
| 6 | voices per person | done: four written ones, all others made from the name |
| 7 | chest in three steps | done: latch, creaking lid, thud; the find follows as `chest_find` |
| 8 | coins that climb in pitch | done: `ladder`, ten steps of the scale |
| 9 | weather | done as sounds: wind with gusts, `rain` with drops from leaves, `storm` with creaks and far thunder, `thunder` for a flash |
| 10 | spell sounds by element | done for level 1: light, heal, stamp, note |
| 11 | mill, forge, clock | mill and clock done, and a fire; the forge is open |
| 12 | silence in the grey land | done by the game: it asks for no loops there |

More details of the sounds:

1. No sound plays the same variant twice in a row where it has more than one.
2. Pitch wanders by a small amount of its own for each sound (`spread`).
3. A sound of low rank gives way to one of high rank when tracks run out.
4. The same sound twice within a few milliseconds plays once (`gap`).
5. Third, sixth and seventh turn minor when the song is in minor.
6. Loops carry single events beside them: bird calls, drops, gusts, creaks,
   crackles, each at its own place between left and right.
7. A loop fades in and out and has no seam.
8. A voice says vowels by the letter: a, e, i, o, u and one for hissing letters.
9. Vally leaps in pitch, Moehrchen stays on one tone, Hasi sings downward.
10. The king speaks low, slowly and with an edge.
11. Each sound has its own share of the room and its own top frequency.
12. Hits are layered: a click, a body that falls in pitch, and dust.
13. The scarecrow's flute is in tune; the check measures it.

## How the game plays it

Sixteen engine tracks: 0 to 7 the song, 8 to 11 loops, 8 to 13 short pieces, 12
to 15 effects and voices. Samples lie ready in `data_samples.json` (one byte a
sample, logarithmic) and are unpacked a little in each frame, or at once when
wanted. A sound whose description differs from the one in the bank is computed
while the game runs; that works, but costs frames in the browser, so run
`gen_samples.jdb` after a change. The check says when the bank is old.

The bank is split by chapter. `data_samples.json` holds what chapter 1 and every
chapter needs, `data_samples_2.json`, `data_samples_3.json` and
`data_samples_4.json` the rest, one for each later chapter; the list
`more_banks` in `data_sounds.json` says which sounds, loops and voices lie there. A
further bank is read when something of it is first asked for. While its file is
not there or not complete, its sounds are silent and the file is looked for again
every three seconds (`bank_again`). A new sound of a chapter belongs into its list.

All four files have to be shipped with the game.

Beside the calls of the contract the module has `STATE`, `SAMPLEOF`, `TEXTOF$`
and `WANTALL` for the checks and for the maker of the bank.

A new speaker in the talks gets a voice from the name by itself. Add the name to
`speech` / `cast` in `data_sounds.json` and run `gen_samples.jdb`, then that
voice lies ready as well. A new long song belongs into the list `early`: its file
is then read at the start and not in the middle of the game.
