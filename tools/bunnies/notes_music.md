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
| j_level | C major | 126 | 2.9 s | once |
| j_find | C major | 112 | 2.1 s | once |
| j_rest | C major | 76 | 6.3 s | once |
| j_down | C minor | 80 | 6.0 s | once |
| j_win | C major | 126 | 7.6 s | once |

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

## Whisper Wood

`wood` is a sample: the first 35 seconds (places 0 to 5 of the order) are worked
out, the rest stands in a simpler form. Written in `gen_songs_wood.jdb`.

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
| 1 | The owl cannot sleep: her motif stops on the second step and never reaches e. `j_lullaby` can end it there |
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
- `whisper` has four variants and almost no room: a false whisper. True ones are
  to have an echo; that needs a second id.
- `thunder` comes without a delay; the game waits after its flash.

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
| 12 | second part of a boss from phase two | half: the part is in the king's song, but follows its place in the loop, not his health |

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

`data_samples.json` has to be shipped with the game.

Beside the calls of the contract the module has `STATE`, `SAMPLEOF`, `TEXTOF$`
and `WANTALL` for the checks and for the maker of the bank.

A new speaker in the talks gets a voice from the name by itself. Add the name to
`speech` / `cast` in `data_sounds.json` and run `gen_samples.jdb`, then that
voice lies ready as well. A new long song belongs into the list `early`: its file
is then read at the start and not in the middle of the game.
