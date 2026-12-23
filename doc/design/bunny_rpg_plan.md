# Three Bunnies and the Grey Zero: plan

A role-playing game for the browser build of jdBasic, written in jdBasic from
the code to the last pixel and note. It is the demo of the sprite, map and
music editors: every figure, tile, map and song in it opens in its editor, can
be changed there, and the change shows in the game.

Status: proposal. Level 1 is built after the plan is agreed.

## 1. The idea

The story is about the tile sets themselves. The land is laid out of tiles, its
creatures are made of frames, its songs of tracks. Baron Zero, tile number 0,
wants all of it empty. Where he has been, the land turns grey, the grid shows,
the creatures stand still on one frame and the song has two tracks left.

Three heroines, one for each editor:

| Heroine | Role | Craft | In battle |
|---|---|---|---|
| Vally | pirate | music: her shanties bring tracks back | attack, speed, tricks |
| Moehrchen | accountant | tiles: her ledger knows where each one belongs | defence, weakens foes |
| Hasi | princess | life: she wakes figures that stand still | healing, light magic |

Each quest solved gives an area something back that can be seen and heard:
colour, moving water, an animal, a track of the song. That is the reward the
player walks through.

## 2. Story and tile sets

Moehrchen closes the yearly books and finds 1024 tiles missing from the realm.
Vally finds a treasure map with blank squares. Hasi has run away from a court
that has gone grey and noticed nothing. The three trails lead to the same
Baron.

| Ch. | Place | Tile set | What the player does | Foe at the end | Comes back |
|---|---|---|---|---|---|
| 1 | Carrot Vale: village, meadow, mill | `set_vale`, `set_rooms` | the three meet, first tile found | Dust Bunny King | spring green, mill wheel |
| 2 | Whisper Wood: giant mushrooms, night | `set_wood` | follow lights, choose whom to trust | the Grey Owl | glow, fireflies |
| 3 | Shell Bay: harbour, beach | `set_bay` | free Kraki, boat licence, warehouse | Tentacle Toni and the Giant Crab | waves, sails |
| 4 | The Audit Vaults: mine and archive | `set_vault` | mine carts, seals, wrong invoices | the Paper Golem | lamps, gold |
| 5 | Dragon Tooth Isle: jungle, temple | `set_isle` | the treasure of Captain Dragon Tooth | the Stone Captain | birds, waterfalls |
| 6 | Ember Forge: volcano | `set_ember` | forge the best weapons | the Cinder Smith | glowing metal |
| 7 | Frost Crown: snow and ice palace | `set_frost` | sliding ice, northern lights | the Mirror Queen | crystal, aurora |
| 8 | Court of Clover: castle, cloud garden | `set_court`, `set_cloud` | Hasi against her own court | the Grey Regent | banners, roses |
| 9 | The Empty Map: the grid itself | `set_zero` | lay the world again, tile by tile | Baron Zero | everything |

Twelve sets of our own. The ready sets `outdoor` and `indoor` stay as they are;
their generator is the model for ours.

The Baron is no monster: he was the first tile and nobody ever used him. The
last battle can be won by force or by giving him a place on the map. That is the
second ending.

Taken over from `fluppi/` and its story paper: Kraki as fourth member from
chapter 3, Oskar, Korwin, Britta with her three exam questions, Toni, Heinz,
Gerda, the blobs, the skill trees.

## 3. What the game can do

The smallest scope is what `fluppi/` has; the right column is new.

| Part | From fluppi | Added |
|---|---|---|
| Levels | XP, level, growth per heroine, skill points | level 1 to 20, choice of a trait every 5 levels, visible changes to the figure, team skills of two |
| Skills | 3 trees of 3 branches with 4 skills | effects that were only names there (steal, reflect, delegate, audit) work |
| Shop | buy, sell | stock and restock, comparison with what is worn, buy back, haggling by Moehrchen, special offer of the day, shops that grow with quests |
| Things | consumables, weapon, armour, accessory | rarity, sets, smith (+1 to +5), cooking and brewing, things seen on the figure |
| Battle | turn based, party of up to 4 | order bar, weak points, states (poison, sleep, grey), guard, timed button for extra damage, foes visible on the map, no random fights |
| Quests | offer, active, done, prerequisites, reward | goals talk, defeat, collect, find, bring, escort, puzzle, choose; quest marks, journal with map, results that show in the world |
| World | maps, doors, chests, persons | day and night, weather, digging, pushing, fishing, secrets, quick travel |
| Company | join the party | camp talks, friendship of the three, 60 finds for the album |
| Saving | one slot | three slots with picture, autosave at doors |
| Control | keyboard | mouse, finger, gamepad |

## 4. Every asset opens in its editor

This rule decides the formats. Read from the editors' source:

| Editor | Limit | What follows |
|---|---|---|
| Sprite | frame up to 64 x 64, 32 frames, 4 layers, 256 colours | a heroine is several files: walk, act, battle, portrait. A large foe is made of parts |
| Map | up to 128 x 128 tiles, 8 layers, one tile set a map | each area has a complete set of its own, a large area is several maps |
| Music | 8 tracks, 12 patterns, 48 bars | a song fits; battle and calm forms are tracks that come and go |

Checked in the source, and binding:

- A save in the sprite or music editor writes only the fields the editor knows.
  Data of the game never stands in `sprite.json` or `song.json`.
- The map editor keeps the `props` of an object as they are. Persons, foes,
  chests, doors, lights and sounds are objects of the kind `own`, with a type and
  an id in `props`. Everything else about them stands in the game's own files.
- The game plays clips by their names and reads the frames from the file. Who
  adds a frame to `walk_down` sees it in the game.

**The way of a change.** The game looks for each file in the visitor's folder
first and then in its own. Editors save into the visitor's folder, so the
original is never lost. The title menu has **Workshop**: a list of all figures,
sets, maps and songs with a picture, whether yours or the original plays, and
**Back to the original**.

**Two gaps in the editors**, both small, both useful to everyone:

1. The Open dialogs list only `/home/user`. They need the folder of the game as
   a second place. Without it a visitor finds nothing to open.
2. The pixels of a tile set cannot be edited: `outdoor.png` has 282,624 pixels,
   the sprite editor takes 131,072, and it saves all frames in one row, which
   breaks the grid of a set. Wanted: **Open tile set**, choose up to 4 x 4
   tiles, draw, and Save puts them back in place. Moving tiles open as frames.

**Check for each asset:** the editor's own functions load it, save it and load
it again; the result must be the same. This runs without a browser, as
`tests/wasm/web_tools_*.jdb` do.

## 5. The look

| | |
|---|---|
| Picture | 640 x 360, shown at 1280 x 720, so each pixel is exactly 2 x 2 |
| Tile | 16 x 16, 40 x 22.5 tiles in view |
| Heroine | frame 48 x 48 on the map, about 40 high; 64 x 64 in battle; portraits 64 x 64 |
| Colours | 22 ramps of six tones with shifted hue, in `tools/bunnies/colors.jdb`; nothing else is used |
| Light | from the upper left, soft shadow to the lower right |
| Outline | dark tone of the own colour, never pure black |

**The bunnies are drawn anew after the pictures in `fluppi/sprites`.** Those
sheets hold 12,513 to 14,140 colours each and a purple fringe, the editor takes
256. What makes each of them herself stays:

- Hasi: mustard cap, orange scarf, pink pullover with the H. New: small crown on
  the cap, wand.
- Moehrchen: pink cap and scarf, violet pullover with lettering, bunny slippers.
  New: glasses, ledger, stamp.
- Vally: pumpkin cap, pink eye patch, heart nose, red pullover with the tree,
  dark ear tips. New: sabre, belt.

**Speed, measured** in Chrome without a window on the development machine (RTX
4070 Ti), 480 x 270, 40 figures and 20 lights:

| Way | ms a frame |
|---|---|
| 6 layers of 128 x 96 drawn whole | 35 to 44 |
| 6 layers, only the part in view | 3.9 |
| map drawn once into two pictures, below and above the figures | 0.8 |
| the same and one layer of moving tiles | 1.2, with 100 figures 1.4 |

So maps are drawn once into two pictures (45 ms for both at 2048 x 1536) and
only moving tiles are drawn each frame. The rest of the 16 ms is for light,
weather and effects. To be measured again in level 1 at 640 x 360 and on a
weaker machine.

## 6. Ten more things for each topic

The rule for all lanes: an idea is finished when at least ten details have been
added to it. These lists are part of the acceptance.

**Heroines.** 1 ears swing a beat behind the step. 2 blinking. 3 scarf in the
wind. 4 breath when standing. 5 own idle act: Vally spins the sabre, Moehrchen
counts, Hasi hums. 6 dust at the feet by ground. 7 footprints in sand and snow.
8 wet after water. 9 reflection in water. 10 head turns to what is near. 11
tired look at low health. 12 weapon worn is the weapon seen.

**Persons and animals.** 1 own silhouette for each. 2 work with props: sweeping,
hammering, fishing. 3 daily path. 4 turn to who speaks. 5 emotes over the head.
6 chicks that follow. 7 butterflies that settle. 8 birds that fly up. 9 a cat
that sleeps in another place each day. 10 fish shadows. 11 children who copy the
player. 12 grey form that stands still.

**Foes.** 1 seen on the map, with sight and hearing. 2 surprise from behind. 3
idle, attack, hurt, down and special clip. 4 change of face at low health. 5
telegraphed attack. 6 weak point to be seen. 7 colour kinds with other habits. 8
groups that work together. 9 can be spared. 10 pieces fly in their colours. 11
entry in the book of beasts. 12 bosses in three phases made of moving parts.

**Ground and plants.** 1 four kinds of each ground tile, mixed by weight. 2
47-piece edges for each ground. 3 second edge row with loose stones. 4 grass
that bends when walked through. 5 grass that can be cut. 6 flowers in groups. 7
crowns that sway. 8 see-through crowns over the player. 9 falling leaves. 10
cloud shadows. 11 worn paths between doors. 12 roots, mushrooms, molehills. 13
heights with cliffs and stairs.

**Water.** 1 four phases. 2 foam at the shore. 3 depth in three tones. 4 mirror
of trees and figures. 5 glitter in sun and moon. 6 rings from rain and steps. 7
water lilies that rock. 8 waterfall with spray. 9 current that carries leaves.
10 mill wheel. 11 fish that jump. 12 stepping stones.

**Houses and rooms.** 1 each roof its own. 2 smoke from chimneys. 3 windows lit
at night. 4 shadow of people in the window. 5 signs that swing. 6 doors that
open. 7 flower boxes. 8 ivy and cracks. 9 washing lines. 10 roof fades when the
player is behind. 11 light falling through windows, with dust in it. 12 clocks
that show game time. 13 drawers and shelves that can be searched.

**Light and time of day.** 1 five moods from dawn to night. 2 lanterns that
flicker. 3 warm light on faces near fire. 4 glow of mushrooms and crystals. 5
long shadows in the evening. 6 rays through crowns. 7 fireflies. 8 stars mirrored
in water. 9 lightning that lights the scene. 10 lamp in caves. 11 mist on the
ground. 12 colour returning in a ring from the found tile.

**Weather and air.** 1 drizzle, rain, storm. 2 puddles that grow. 3 splashes. 4
snow that settles. 5 wind that all plants follow. 6 pollen in spring. 7 leaves
in autumn. 8 heat shimmer. 9 mist banks. 10 rainbow after rain. 11 persons run
for shelter. 12 the music gets darker.

**Battle scene.** 1 ground of the place where the foe stood, in four depths. 2
curtain of tiles as entry. 3 camera zoom. 4 short stop on a hit. 5 shake. 6
numbers that jump. 7 afterimages. 8 full picture for the great skills. 9 light of
spells on all figures. 10 weather goes on. 11 onlookers in the back. 12 victory
pose for each heroine. 13 slow last hit.

**Shop.** 1 goods lie on the shelves and disappear when bought. 2 keeper reacts
to what is looked at. 3 coins fly one by one. 4 scales that tip while haggling.
5 cat on the counter. 6 bell at the door. 7 heroine shows the thing worn. 8 green
and red numbers for the difference. 9 sold-out signs. 10 offer of the day on a
slate. 11 regular customer's card. 12 other customers. 13 receipt written by
Moehrchen.

**Menus and texts.** 1 frame out of wood and paper from our own tiles. 2
pixel font. 3 portraits with four moods. 4 text that types with a voice sound per
person. 5 shaking and coloured words. 6 pages that turn. 7 bars that run after. 8
map with drawn places. 9 journal in Moehrchen's hand. 10 icons for each thing. 11
key hints that follow the device used. 12 large text and quiet effects as
options.

**Music.** 1 own song for each area. 2 own motif for each heroine, met again in
all songs. 3 grey form with two tracks, tracks return with quests. 4 battle form
without a break. 5 night form. 6 change on the bar. 7 quieter while speaking. 8
filter behind doors and under water. 9 real parts A, B, C and a bridge. 10 fills
before each part. 11 short pieces for level, find, rest, defeat. 12 bosses with
a second part from phase two.

**Sounds.** 1 steps by ground. 2 wind, brook, birds and crickets by place and
hour. 3 places come from left or right. 4 three kinds of each hit. 5 menu tones
in the key of the song. 6 voices per person. 7 chest in three steps. 8 coins that
climb in pitch. 9 weather. 10 spell sounds by element. 11 mill, forge, clock. 12
silence in the grey land.

**Quests.** 1 each says something about a person. 2 more than one way to solve. 3
the place looks different after. 4 the persons remember. 5 clues in the picture,
not only in text. 6 no quest of pure counting. 7 rewards that are used. 8 a funny
turn. 9 chains over chapters. 10 hidden quests. 11 a remark from each heroine. 12
hint after a while without progress.

## 7. Level 1: Carrot Vale

About 20 minutes of play, everything finished to the standard of the whole game.

**Story.** Vally wakes in the hay with a treasure map that has blank squares. In
the village the mill stands still and a corner of the meadow has lost its colour.
Moehrchen misses 1024 tiles and takes Vally for the thief. In the shop a
suspiciously elegant customer has no money but a crown under her cap. The three
go down into the mill cellar.

**Maps**

- `map_vale`, 96 x 72 outdoors: village square with well and market, six houses,
  Moehrchen's office, shop, mill at the brook, orchard, carrot fields, pond,
  bridge, edge of the wood, the grey corner, two secrets.
- `map_rooms`, 80 x 48: Vally's loft, office, shop, bakery, mill, cellar in
  three rooms with a puzzle and the boss.

**Figures.** Three heroines (walk, act, battle, portrait), 8 persons, 5 animals, 4
kinds of foes (blob, dust bunny, grey carrot, paper moth), Dust Bunny King.

**Quests**

| | Quest | Kind |
|---|---|---|
| Main | The missing tiles: loft, office, shop, mill, cellar, first tile | story |
| Side | Paperwork: sort the office's receipts | puzzle, Moehrchen joins |
| Side | First purchases: haggle for the baker | shop |
| Side | Blobs in the carrots: drive them off or lead them to the pond | choice |
| Side | The chicks and the cat: bring five chicks home | escort |
| Hidden | The scarecrow's song: play four notes | secret |

**Shop.** 14 things, haggling, comparison, buy back, offer of the day.

**Progress.** Levels 1 to 4, the first two tiers of each skill tree.

**Music.** Vale by day, vale by night, rooms, battle, boss, four short pieces.

**Accepted when**

1. it plays from the title to the end of the chapter in the browser, saving and
   loading included;
2. a test program plays it from start to end on its own;
3. each asset passes the check of section 4, and in the browser a cap painted
   blue, a moved tree and a changed melody show in the game;
4. a frame stays below 8 ms on the development machine, and the time on a weaker
   machine is measured and written down;
5. the lists of section 6 are ticked, with a picture for each;
6. all pictures have been looked at enlarged, not only counted.

Then we go through it together. What we learn goes into this plan before
chapter 2.

## 8. Four lanes

| Lane | Who | Makes | Owns |
|---|---|---|---|
| 1 Sprites | agent | heroines, persons, animals, foes, portraits, icons, effects | `tools/bunnies/gen_sprites*.jdb`, `hero_* npc_* foe_* face_* icon_* fx_*` |
| 2 Tiles and maps | agent | tile sets, maps with objects, battle grounds, menu frames | `tools/bunnies/gen_tiles*.jdb`, `gen_maps*.jdb`, `set_* map_* ground_*` |
| 3 Music and sound | agent | songs, forms, short pieces, sounds | `tools/bunnies/gen_songs*.jdb`, `bunny_sound.jdb`, `song_*` |
| 4 Story and game | main session | story, texts, engine, battle, shop, quests, saving, Workshop, editor gaps, putting it together | the rest |

- Everything lies flat in `wasm/programs/bunnies/`; the web build embeds one
  folder level of `.jdb`, `.png` and `.json`.
- Assets come from jdBasic programs in the repository, as `outdoor.png` does.
- The lanes work side by side in one tree on `feat/bunnies`, each in its own
  files. Only the main session commits.
- Before the lanes start, the main session writes the contract: palette, sizes,
  names of files, clips, layers and object types, plus placeholder files. So the
  game runs from the first hour, and real assets replace the placeholders.
- Each lane shows its work as enlarged picture sheets or rendered sound, and
  goes on until the lists of section 6 are met.

**Order for level 1:** contract and placeholders; the three lanes and the engine
at the same time; first assembly; second round of details after looking at it;
tests in the browser; walk through it together.

## 9. Open decisions

1. **Language of the game texts.** Proposal: German and English from the start,
   switched in the title menu, all texts in two files.
2. **The two changes to the editors** of section 4. Proposal: do both, as part of
   level 1. Without them the assets can only be reached by copying files, and tile
   pixels not at all.
3. **The bunnies drawn anew** in the look of the old pictures. Proposal: yes; the
   first step is one sheet of the three for approval before all clips are drawn.

## 10. Risks

- **Quality of the drawn figures.** The largest one. So the three heroines come
  first and are approved before the rest follows.
- **Weak machines and phones.** Not measured yet. Weather and light get steps.
- **Two sources of truth.** A generator run again overwrites a change made in an
  editor. A file marked as finished by hand is left alone by its generator.
- **The online page** gets the game only with a new build of the runtime and an
  upload, both on request.
