# Three Bunnies: the contract between the lanes

Plan and story: `doc/design/bunny_rpg_plan.md`. This file fixes what the lanes
rely on. A change here goes through the main session.

## Where things lie

- The game and all its files: `wasm/programs/bunnies/`, flat, no subfolders. In
  the browser that is `/bunnies/`.
- Generators and checks: `tools/bunnies/`. Working pictures: `tmp/bunnies/`
  (not in git).
- Everything is made by jdBasic programs. No Python, no pictures from elsewhere.
- Run jdBasic as `D:/usr/dev/cc/build_test/jdBasic.exe` from the root of this
  worktree, with `JDBASIC_PATH=D:/usr/dev/cc/lib`.

| Lane | Files it owns |
|---|---|
| sprites | `tools/bunnies/gen_sprites*.jdb`, `hero_* face_* npc_* animal_* foe_* icon_* fx_* prop_*` |
| tiles | `tools/bunnies/gen_tiles*.jdb`, `tools/bunnies/gen_maps*.jdb`, `set_* map_*` |
| music | `tools/bunnies/gen_songs*.jdb`, `song_*`, `bunny_sound.jdb` |
| main | everything else, this file included |

A chapter after the first comes as a pack of its own. `data_game.json` names
for it `pack`, `maps`, `flag` and `files`; `tools/bunnies/gen_packs.jdb` writes
`packs.json` from that. Run it after adding a file. Chapter 1 must run with the
files that are in no later pack: `test_story.jdb <folder> - vale <game folder>`
plays it in such a folder.

`tools/bunnies/colors.jdb` is shared and read-only for the lanes.

## Look

- Tile 16 x 16. Picture 640 x 360, shown twice as large, so every pixel counts.
- Light from the upper left. Soft shadow to the lower right, colour `SHADE`.
- Outlines in the darkest tone of the own ramp, not black. No gradients made of
  many colours, no blur, no half-transparent pixels except `SHADE`.
- Colours only from the ramps in `colors.jdb`: six tones each, dark to light,
  hue shifted. A new ramp is a request to the main session.
- Text is never part of a picture. The jumpers of the heroines are plain.

## Files must survive their editor

Loading a file with the editor's own functions, saving it and loading it again
gives the same. `tests/wasm/web_tools_{sprite,tiles,music}.jdb` show how to call
those functions without a browser. Each lane has a program
`tools/bunnies/check_<lane>.jdb` that does this for every file it owns and
prints `RESULTS: n passed, m failed`.

Editor limits: sprite frame up to 64 x 64, 32 frames in one row, 4 layers, 256
colours. Map up to 128 x 128, 8 layers, one tile set. Song 8 tracks, 12 patterns,
48 entries in the order.

A save keeps only fields the editor knows. Nothing of the game stands in a
sprite or song file. In maps, data of the game stands in the `props` of objects.

## Sprites

Every sprite is `<name>.png` and `<name>.json` in the form of the sprite editor,
with named clips and, where it helps whoever edits it, named layers (`body`,
`clothes`, `face`, `tool`). The feet stand on the row 4 above the lower edge, in
the middle. The game plays clips by name; a missing clip falls back to `idle`,
then to the first.

| File | Frame | Clips |
|---|---|---|
| `hero_<h>_walk` | 48 | `idle_down idle_up idle_left idle_right` 2 frames, `walk_...` 6 frames each: 32 in all. Left and right are drawn, not mirrored |
| `hero_<h>_act` | 48 | `idle_special blink wave cheer surprised sad sleep sit pickup dig push` |
| `hero_<h>_battle` | 64 | facing left: `ready attack cast guard hurt down victory item` |
| `face_<h>` | 64 | one frame each: `neutral happy angry surprised sad thinking` |
| `npc_<id>` | 48 | `idle_down walk_down walk_up walk_left walk_right work talk` |
| `face_<id>` | 64 | `neutral happy angry` |
| `animal_<id>` | 32 | `idle move special` |
| `foe_<id>` | 64 | facing right: `idle move attack special hurt down` |
| `foe_king_<q>` | 64 | the boss is 128 x 128 in four files, q is `tl tr bl br`, same clips and frames in all four, facing right |
| `icon_items` | 24 | one frame an item, a clip named after each item id |
| `icon_ui` | 16 | clips named as below |
| `icon_emotes` | 16 | `alert question heart music sleep angry dots idea sweat star` |
| `fx_<id>` | 64 | one clip `play` |
| `prop_<id>` | up to 64 | `idle`, and `open` or `on` where named |

Ids of level 1:

- h: `vally moehrchen hasi`
- npc: `mayor` (old hare with chain), `keeper` (shop, badger lady), `baker`
  (mole), `miller` (tall goat), `granny` (hedgehog), `kid` (small rabbit),
  `farmer` (sheep), `cat_lady` (fox with shawl)
- animal: `chick cat butterfly bird frog`
- foe: `blobb dustbunny greycarrot papermoth`
- icon_items: `carrot bread jam potion big_potion tonic antidote wood_sword
  iron_sword stamp steel_stamp wand star_wand cloth_vest leather_vest apron ring
  lucky_clover slime dust ledger map_blank key_mill first_tile flour honey`
- icon_ui: `coin heart star attack defence speed magic up down quest quest_done
  bag shield book gear save sun moon cloud cursor lock check cross clock`
- fx: `slash hit heal spark stamp dust level guard poison sleep grey stars note
  smoke`
- prop: `chest millwheel windsail scarecrow bell tile_first well_bucket sign_shop
  smoke_chimney scale`

## Tile sets

`set_<id>.png` 16 tiles in a row and `set_<id>.json` in the form of
`wasm/CONTRACT.md`, section "Tile sets", with groups, terrains, random mixes,
stamps, anims and solid. `tools/gen_tilesets.jdb` is the model; it stays
unchanged, take what you need over into your own generator.

- `set_vale`: outdoors, spring. `set_vale_grey.png` is the same sheet in the
  Baron's grey, with a thin grid line at the left and upper edge of each tile.
- `set_rooms`: all indoor places of level 1 and the cellar.
- `set_menu`: frames for windows, buttons and bars from 16 x 16 tiles. Groups
  `Window`, `Paper`, `Button`, `Button on`, `Slot`, each of 9 tiles: three rows
  of upper left, upper, upper right, left, middle, right, lower left, lower,
  lower right.

## Maps

Layers, from the bottom up, exactly these names:

| Layer | Holds | above |
|---|---|---|
| `ground` | full cover of ground tiles | no |
| `detail` | edges, flowers, worn spots, water edges | no |
| `things` | trunks, walls, furniture; blocks by the set's `solid` list | no |
| `shade` | soft shadows, alpha 110 | no |
| `solid` | cells that block without a picture of their own, alpha 0 | no |
| `above` | crowns, upper parts | yes |
| `roof` | roofs and wall tops that fade when the player is behind them | yes |

Moving tiles only in `ground`, `detail` and `things`. Maps of level 1:

- `map_vale` 96 x 72, set_vale. `map_rooms` 80 x 48, set_rooms, the rooms lie
  apart from each other with empty cells between.
- `map_fight_vale`, `map_fight_cellar`: 40 x 23, the battle ground seen from the
  side at an angle. Rows 0 to 9 are the distance, the figures stand in rows 11
  to 19, foes in the left half, heroines in the right half, free of things.

Objects have kind `own`, a `name` that is unique in the map, a place in pixels,
and `props` with `type`:

| type | further props |
|---|---|
| `start` | `face` (down up left right) |
| `person` | `id` (npc or hero id), `face`, `path` (names of `spot` objects, separated by blanks, may be left out) |
| `spot` | |
| `animal` | `id`, `roam` in pixels |
| `foe` | `id`, `level`, `roam` in pixels, `group` (foe ids separated by blanks) |
| `chest` | `item`, `count`, `coins` |
| `door` | `map`, `to` (name of an object in that map), `face`, `lock` (item id) |
| `sign` | `text` (text id) |
| `light` | `color` (`warm cool green pink`), `size` in pixels, `flicker` 0 or 1, `night` 1 when only lit at night |
| `sound` | `id` (sound id), `size` in pixels |
| `area` | `id`, an area with `w` and `h`: names a place or starts an event |
| `grey` | `id`, an area that lies in grey until it is solved |
| `prop` | `id` (prop sprite), `front` 1 when drawn above figures |
| `search` | `text` (text id), `item`, `coins`: drawers, shelves, haystacks |
| `push` | `id`: a crate to push |
| `plate` | `id`: a plate the crate belongs on |
| `dig` | `item`, `coins` |

Names the story needs. In `map_vale`: persons `mayor keeper_out baker miller
granny kid farmer cat_lady`, doors `door_loft door_office door_shop door_bakery
door_mill`, areas `area_square area_mill area_wood area_pond area_field
area_scarecrow`, greys `grey_meadow grey_mill`, animals `chick1` to `chick5`,
`cat`, area `area_nest`, prop `scarecrow`, `millwheel`. In `map_rooms`: the
other sides `in_loft in_office in_shop in_bakery in_mill in_cellar1 in_cellar2
in_cellar3` and doors back `out_...`, `start` in the loft, persons `moehrchen`
(office), `keeper` (shop, behind the counter), `hasi` (shop), spots `slot1` to
`slot8` for goods on the shelves, `push1 push2 push3` and `plate1 plate2 plate3`
in cellar 2, `area_king` in cellar 3.

## Music and sound

`song_<id>.json`, made with the functions of `wasm/programs/tools/music.jdb`, so
that it opens there. Tracks always in this order: 0 drums, 1 bass, 2 chords, 3
lead, 4 second voice, 5 arpeggio, 6 colour, 7 extra. In the grey form only 2 and
5 play, so these two must carry the song alone.

Ids: `title vale_day vale_night rooms battle king`, and the short pieces
`j_level j_find j_rest j_down j_win`.

`bunny_sound.jdb` is a module, `EXPORT MODULE BUNNY_SOUND`:

| Call | |
|---|---|
| `SETUP(finder@)` | once, after a key or click; `finder@(name$)` answers the path of a file |
| `SONG(id$)` | goes over to a song on the next bar; `""` fades to silence |
| `JINGLE(id$)` | plays a short piece over the lowered song, which then goes on |
| `TRACKS(list)` | the tracks that may sound, `[]` for all |
| `SFX(id$, pan, level)` | pan 0 left to 1 right, 0.5 middle |
| `AMBIENT(id$, level, pan)` | a sound that goes on, level 0 to 1 set in each frame |
| `VOICE(who$, letter$)` | one syllable of a speaking figure |
| `DUCK(on)` | lowers the music while someone speaks |
| `LEVELS(music, effects)` | volumes 0 to 1 |
| `UPDATE()` | once a frame |

Sounds: `step_grass step_path step_wood step_stone step_water ok cancel move
page coin chest_open chest_find door locked bell_shop buy sell haggle swing hit1
hit2 hit3 crit miss guard hurt cast_light cast_heal cast_stamp cast_note poison
down level quest quest_done save push plate dig search splash emote reveal king_roar`.
Ambient: `wind brook birds crickets mill clock fire`.

## Content is data

The programs hold mechanics only. Texts, talks, scenes, triggers, quests, things,
foes, skills, shops, weather, light, sounds and numbers of the rules stand in
JSON files (`data_*.json`, `text_de.json`, `text_en.json`, maps). A new chapter
is new files, no new code. No id of a person, thing, map or quest appears in a
program. The sounds of `bunny_sound.jdb` are described in `data_sounds.json`
(music lane), which the module reads through `finder@`.

## Chapter 2: Whisper Wood

Story and rules: `doc/design/bunny_rpg_chapter2.md`. All that stands above goes
on. New ramps in `colors.jdb`: `moss` (leaves and ground at night), `bark`
(trunks at night), `glow` (turquoise light), `fungus` (pink light). Warm yellow
(`gold`, `mustard`) is kept for what can be trusted.

**Bosses of parts that move on their own.** A boss is a list of sprites with a
place, not four quarters. The owl: `foe_owl_body_t`, `foe_owl_body_b`,
`foe_owl_wing_l`, `foe_owl_wing_r`, `foe_owl_head`, each 64 x 64, facing right,
each with its own clips `idle attack special hurt down`; the head also `closed`
(eyes shut), `turn` (all the way round) and `tired` (low health). Notes for the
engine go into `tools/bunnies/notes_sprites.md`: the place of
each part, seen from the middle of the feet, and the order of drawing.

**Ids.** npc and face: `glimmer flunker unke puschel quabbel prickle badger owl`.
Foe: `wisp morel owlet bramble fogshark` (`fogshark` also with the clip `fin`,
the fin alone, for the map). Animal: `moth snail bat dormouse deer`. Prop:
`glowcap` (`idle`, `on`), `bouncecap` (`idle`, `on`), `lantern`.

**Tile sets and maps.** `set_wood` with `set_wood_grey.png`, `set_hollow`; maps
`map_wood`, `map_hollow`, `map_fight_wood`, `map_fight_owl`. The crowns of thick
woods must be able to fade over the player as single trees do: they go to `roof`,
in pieces of at most 12 x 12 cells that belong together. Glow caps and pools
have moving tiles. Mist, rain, rays, reflections and lights are the engine's.

**Songs.** `wood wood_library owl`. `owl` has a second part that the game enters when the phase changes: the notes name the
first and last place in the order of each part.

**Weather sounds** (ambient): `rain storm`, sounds `thunder bounce glow_on
whisper whisper_true` (the true one has an echo).

**Fields that came with chapter 2.**

| File | Field | Meaning |
|---|---|---|
| `data_game.json` | `chapters` | name, quest, end texts, `jingle`, `lost_scene`, and `wake`: a list of `[condition, map, place]`, the first that holds |
| `data_world.json` | `maps.<map>.doors` | a door that plays a `scene` while its `need` does not hold |
| | `maps.<map>.stands` | `[condition, place]` of a person that moves on with the story; the place `""` means that it left |
| | `maps.<map>.shadow` | the shadow from above: where, how often, what wakes |
| | `maps.<map>.glows` | from when on the glow caps are lit all the time |
| | `clips`, `looks` | clip or sheet of a person once a condition holds |
| | `places."<map>/<place>"` | name, song and sound of a single room |
| | `triggers[].near` | `[name, pixels]` in place of an area |
| `data_battle.json` | `bosses.<id>.phases`, `state_clips`, `onlookers`, `songs.<map>` | songs of a phase, the clip that shows a state, who watches, the song of a battlefield |
| `data_foes.json` | `from`, `once` | condition for the book of beasts, a foe that comes only once |
| | moves of kind `sip`, `call` with `count`, state `held`, `clip` | sips magic, calls relatives, holds until it is hit |
| `data_talk.json` | the name of a thing | a sign or thing to search that has a talk of its own |
| maps | door `need`, `shut` | the text that a closed door shows |

Conditions know `taken.<map>/<name>`. Steps and effects of a scene: `glow`,
`begin <chapter>`, `boon <state> <turns>` (help in the next battle). An answer of
`ask` may end in `?condition`.

## Chapter 3: Shell Bay

Story and rules: `doc/design/bunny_rpg_chapter3.md`. All that stands above goes
on. New ramps in `colors.jdb`: `sea` (living water of the bay), `coral` (what
lives and glows by day), `drift` (sun-bleached wood), `kelp` (weed and wet
green). `sand`, `water`, `stone` and `snow` (foam, sails) are there already.
Grey is the still sea. Warm yellow stays with what can be trusted.

**Two water levels in one map.** A map of the bay has one more layer, `tide`,
between `shade` and `solid`. It holds the sea of high water: where it has a
tile, that cell is water at high water and ground at low water.

- At low water the layer is not drawn. `ground`, `detail` and `things` below it
  show the harbour floor: wet sand, shells, wrecks, weed.
- At high water it is drawn over them, and its cells stop feet and carry the
  boat. Moving tiles are allowed in `tide`.
- The edge of the sea at low water is ordinary water in `ground`, as before.
- An object may carry `when`: `tide.low` or `tide.high` (a find on the floor, a
  buoy that floats). The conditions of the rules know both words.
- New object types: `pier` (a place where the boat lands and is boarded, with
  `face`), `bell` (`id`: turns the tide), and the prop `boat`.
- Nothing that can be taken lies under `above` or `roof`, and every way and
  every find is checked at both levels.

**Kraki** is a girl, a small squid, and she hugs with all eight arms.

**Ids.** npc and face: `britta toni kraki gerda heinz sailor_a sailor_b sailor_c
shellman keeper_light`. Foe: `crab jelly gull barnacle greysailor`. Boss in
parts as the owl, places in `notes_sprites.md`: `foe_bigcrab_body`,
`foe_bigcrab_claw_l`, `foe_bigcrab_claw_r`, `foe_bigcrab_eyes`, and
`foe_toni_rider` who sits on it from the second part on; clips `idle attack
special hurt down`, the claws also `hold` and `open`. Helper in battle:
`ally_kraki`, 64, facing left, clips `idle hug ink cheer`. `npc_kraki` also has
the clips `hug` and `caged`. Animal: `gull crabling seal pelican starfish
fishcat`. Prop: `boat` (`idle`, `sail`, 64), `buoy`, `tidebell` (`idle`, `on`),
`cage` (`idle`, `open`).

**Tile sets and maps.** `set_bay` with `set_bay_grey.png`, `set_bay_rooms`; maps
`map_bay`, `map_bay_rooms`, `map_fight_bay`, `map_fight_floor`. Water is the
costliest step of a frame: moving water tiles have at most four phases, and the
set says in its notes how many moving cells one screen of the quay holds.

**Songs.** `bay bay_tavern bay_fight toni`. `toni` has three parts for the three
parts of the battle. `bay` has a grey form without waves, and Vally's shanty as
four tracks or lines that come back one by one.

**Sounds:** ambient `surf_low surf_high rigging`, sounds `gull tide_bell hull
bubbles hug fib_whistle splash_boat`. Voices: `kraki` (bubbles with a tune).

**Samples first**, one each, before the rest is made: Toni, the Giant Crab and
Kraki with portraits; one piece of the quay, `map_bay_sample`, 60 x 40, that
shows both water levels, a pier with the boat and the tide bell; thirty seconds
of `bay` with its grey form, and the sounds of the tide.

### The whole chapter 3

**The still sea.** Until the tile is freed (`flag.bay_saved`) the sea has no
waves and no wind: moving water tiles hold their first picture, the boat is
rowed (clip `idle` also when it moves), no sail fills. The tide bell still
calls the water in and out; it comes flat, like glass. After the tile: waves,
wind, sails.

**Limits the samples found.** `tide` is the eighth layer, so a bay map has no
layer `pieces`: roofs that are to fade one by one must not touch. A place that
is reached only by boat carries `when=tide.high` on its objects. An `npc_`
sheet holds 32 pictures; a further clip needs a sheet of its own. A spot with
`shore=1` is where the sea sets down whom it has caught: one near every stair
of the quay and on every island.

**`map_bay`, 112 x 80.** The path from the wood comes in from the north. Names
the story needs:

- start and ways: spot `from_wood` (arrival, face down), door `door_wood`
  (map=map_wood to=from_bay). In `map_wood`: door `door_bay` (map=map_bay
  to=from_wood), spot `from_bay`, signpost sign `way_bay` (text=sign.to_bay)
  where the main path of the wood passes it.
- doors: `door_office door_tavern door_smithy door_lighthouse` and
  `door_warehouse` (lock=key_warehouse) on the land side; `door_warehouse_back`
  beside `pier_warehouse`; `door_ship` on the deck of the grey ship beside
  `pier_ship`. The grey ship lies in the outer harbour, unpainted, without a
  name, sails or flags; it rests on the floor at low water.
- piers: `pier_quay` (home=1), `pier_warehouse`, `pier_ship`, `pier_light`,
  `pier_nest` (a rock island with a gull's nest), `pier_bottle` (a sand bank),
  `pier_far` (the far island, at the edge of the map).
- `bell_tide` (type bell, id=tidebell) before the harbour office.
- persons (id as the name): `toni` at the fish market with prop `cage_kraki`
  (id=cage) beside him, `kraki` beside the cage, `heinz` before the smithy,
  `sailor_a sailor_b sailor_c` on the quay wall, `shellman` on the pier,
  `keeper_light` at the lighthouse.
- areas: `area_quay` (the first steps onto the quay), `area_market`,
  `area_beach`, `area_floor`, `area_ship` (the deck), `area_den` (the dry
  floor under the bow of the grey ship, when=tide.low, wide enough for a
  battle scene), `area_buoy1 area_buoy2 area_buoy3` (water round three props
  `buoy`, in the inner harbour).
- spots: `spot_look` (the edge of the quay where one sees the whole harbour),
  `spot_idea` (on the quay with the grey ship in view), `foot_ship` (at the foot of the rope ladder, when=tide.low), `under_ship` (on the
  floor, when=tide.low), shore spots.
- searches: `ship_bell` (a bell half in the sand on the floor, when=tide.low),
  `bottle1` to `bottle5` (three on the floor with when=tide.low, one on the
  sand bank, one on the far island), `nest` (on the rock island), `ice_box`
  (at the fish market), `tide_table`, signs `sign_light`, `sign_tavern`,
  `way_harbour`; at least twelve more finds of your own (chests, digs,
  searches, half of them only at low water), items from the list below.
- foes: `crab` on the beach and floor, `jelly` in rock pools (when=tide.low),
  `gull` at the lighthouse, `barnacle` at the wrecks (when=tide.low),
  `greysailor` near the grey ship (when=tide.low); levels 7 to 9, about 14.
- animals `gull crabling seal pelican starfish fishcat`, lights, sounds
  `surf_low` and `surf_high` with `when`.

**`map_bay_rooms`, 80 x 48, `set_bay_rooms`**, rooms apart as in `map_rooms`:
`in_office` (person `britta`, search `exam_board`), `in_tavern` (person
`gerda`, spot `table` with room for four, search `beer_tap`), `in_smithy`
(spot `anvil`), `in_warehouse` and `in_warehouse_back` (ground floor: search
`ledger`, shelves of jars `jars`; door `stairs_up` to `in_loft`), `in_loft`
(upper floor: chest `chest_key` item=key_cage, search `baron_letter`, door
`stairs_down`), `in_lighthouse` (search `lamp`), `in_ship` (the belly of the
grey ship, bare ribs, no cargo: search `bow`, spot `ship_middle`, door
`hatch` to `under_ship` with when=tide.low). Doors back are `out_<name>`; the ship has two, `out_ship` to the deck with when=tide.high and `out_ship_low` to `foot_ship` with when=tide.low, as `door_ship_low` at the rope ladder leads into it at low water. The game leaves out a door whose `when` does not hold.

**Battle grounds:** `map_fight_bay` (beach, the sea a line far out) and
`map_fight_floor` (dry harbour floor between hulls; the sea rises in the last
part: the engine draws the water, leave rows 20 to 22 free of things).

**Items of the chapter** (icons in a third sheet `icon_bay`): `beer ice
shell crab_shell sea_glass spyglass sea_boots ship_bell kraki_ink licence
key_cage key_warehouse bottle_letter shell_blade coral_wand tide_stamp
crab_vest net_vest pearl_ring rum_cake fish_soup bay_tile`.

**Figures still to make:** npc and face `britta gerda heinz sailor_a sailor_b
sailor_c shellman keeper_light`; foes `crab jelly gull barnacle greysailor`;
animals `gull crabling seal pelican starfish fishcat`; props `buoy cage`
(`idle`, `open`); fx `ink hug wave net`; `hero_<h>_battle` gains nothing new.
Toni after the battle is `npc_toni` as he is.

**Songs still to make:** `bay_tavern`, `bay_fight`, `toni` in three parts,
the shanty in four lines (as `parts` of `bay`, one more line with each of the
flags `line_a line_b line_c shanty`), jingles as needed, Kraki's voice, sounds
`rigging hull wave_in`. The sound bank is split by chapter:
`data_samples.json` holds what chapter 1 needs, `data_samples_2.json` and
`data_samples_3.json` the rest, and `bunny_sound.jdb` reads a further bank
when a sound of it is first asked for.

## Chapter 4: The Audit Vaults

Story and rules: `doc/design/bunny_rpg_chapter4.md`. All that stands above goes
on.

**Ids.** npc and face: `auditor clerk foreman gatekeeper lampman mechanic mole_a
mole_b`; their `face_` sheets also have `sad`. Animal: `canary cavebat glowworm
mouse pony` (`bat` is the bat of Whisper Wood). Foe: `inkbat clipbeetle
tapesnake stamp greyclerk`. Boss in parts as the owl, places in
`notes_sprites.md`: `foe_golem_arm_l`, `foe_golem_arm_r`, `foe_golem_body_b`,
`foe_golem_body_t`, `foe_golem_chest`, `foe_golem_shoulder_l`,
`foe_golem_shoulder_r`, `foe_golem_head`, each 64 x 64, clips `idle attack
special hurt down`; the chest also `letter`. Prop: `cart` (48, `idle roll
roll_ns ride ride_ns`), `sheets` (`idle`, `on`), `formheap` (`idle`, `open`),
`ship_1 ship_2 ship_3` (64, `idle`, `sail`, as `boat`; the number is the paint,
and the three heroines are part of the picture).

**Items of the chapter** (icons in a fourth sheet `icon_vault`): `needle taper
malt gift_letter vault_tile miners_lamp seal_ring abacus captain_hat`. The
sheets beside `icon_items` are listed in `more_icons` of `bunny_core.jdb`.

**Tile sets and maps.** `set_vault` with `set_vault_grey.png`,
`set_vault_rooms`; maps `map_sea` (64 x 48, `set_bay`), `map_vault` (112 x 80),
`map_vault_rooms` (80 x 48), `map_fight_vault`, `map_fight_archive`,
`map_vault_sample` (48 x 32).

**The track.** A map with rails has one more layer, `rails`, between `detail`
and `things`. The stamps of the tile set name its pieces: `Rail <sides>` by the
sides the track leaves a cell by, `Buffer <side>` by its open side, sides as the
letters `n e s w`. The picture of a cart is the stamp that the map names as
`cart` in `data_world.json`. A plan names the track under `rails`, each entry
one run of cells from corner to corner; `gen_maps.jdb` lays the layer and gives
switches and levers their tiles. Where a cart stands and how a switch is set is
kept with the game, by `<map>/<name>`.

**Object types.**

| type | further props | What the game does |
|---|---|---|
| `cart` | `at` (name of a buffer) | stands in the cell beside its buffer. Used, the party rides to the next buffer, as the switches lie; where the track leads to none, the text `cart.stuck` is shown |
| `buffer` | | the end of a track, in the cell of a `Buffer` tile |
| `switch` | `set` (`straight` or `turned`), `sides` (stem, straight on, branch), `tiles` (the tile of each position). A plan gives `stem` and `set`, the generator writes `sides` and `tiles` | a cart that comes from the stem leaves by the side that is set; from the other sides it leaves by the stem |
| `lever` | `switch` (name of a switch), `tiles` (written by the generator) | used, it throws that switch. Its cell is a wall |
| `seal` | `id`, `game` (a game of `data_games.json`, `seal` when left out), an area with `w` and `h` | used, it plays the game; won, `flag seal_<id>` is set. A seal whose name has a talk in `data_talk.json` plays that talk and no game. While `flag.seal_<id>` holds, the cells of its area are no walls. The seal carries `when=!flag.seal_<id>`, the open door is a `swap` with `when=flag.seal_<id>` |
| `lamp` | `lit` 0 or 1 | one with `lit=0` can be used until `flag.<name>` holds. It needs the item that the map names as `lamp_needs`, else the text `lamp.no_flame` is shown. Lit, it sets `flag <name>` and `flag clear_<name>` and adds one to the flag `lamps`. Its glow is a `light` with `when=flag.<name>`, its lit picture a `swap`; a `grey` with `id=<name>` is cleared by it |
| `gust` | `dir` (`n e s w`), `force` (40 when left out), an area with `w` and `h` | pushes the ship that way while it is inside, in swells. A gust that drives the ship on a rock sets it back to the last buoy it passed, or to where it came onto the map |
| `wave` | `dir`, an area with `w` and `h` | carries a ship that is steered the same way |
| `spot` named `buoy_1`, `buoy_2`, ... | | the buoys of a crossing, passed in their order; how many are passed stands in the flag `buoy_<map>` |
| `spot` | `talk` (a talk of `data_talk.json`) | can be used and plays that talk |

**Fields that came with chapter 4.**

| File | Field | Meaning |
|---|---|---|
| `data_world.json` | `storm` | where a map has gusts or waves: `sail`, the speed of the ship in pixels a second; `gust`, the share of the `force` of a gust that pushes; `wave`, the speed a wave adds |
| | `maps.<map>.ship` | the beginning of the name of the sheets of the vessel that is drawn at sea, in place of the boat; the number of the flag `ship_paint` follows it, 1 when the flag is not set |
| | `maps.<map>.cart_song` | `[song, cells]`: a ride over at least that many cells plays the song, and the song of the place comes back at the buffer |
| | `maps.<map>.behind` | boxes `[col, row, cols, rows]`: there the layers above the figures are drawn under them, over the sea of high water (the far rail of the grey ship, and its hull for the boat that lies alongside) |
| | `maps.<map>.lamp_needs` | the item a lamp of the map is lit with |
| | `maps.<map>.gloom` | `color`, `alpha`, `until`: the map lies in the dark until the condition holds, with a hole at every light that burns |
| | `maps.<map>.cart` | the name of the stamp of the tile set that is the picture of a cart |
| `data_foes.json` | `sheets` | `to`, `after`, `back`: up to the phase `to` a blow tears sheets off the foe; after `after` rounds they fly back and mend it by the share `back` of that blow. A blow on the weak point stamps all that lie there, and they stay |
| | `sum` | `from`, `game`, `power`, `heal`, `state`, `turns`: from the phase `from` on the foe shows an invoice of that game of `data_games.json`. A skill of kind `strip` stamps one line of it: the wrong line hurts the foe by the magic of the heroine times `power` and puts `state` on it for `turns`, a right line mends it by the share `heal`. Then a new invoice is shown |
| | `phase_do.<phase>.after` | beside `state`, `turns`, `spare` and `spare_state` of the phase: `hero`, `state`, `turns`, `foe_state`, `foe_turns`, `tell`. When the state of the phase ends on that heroine, she gets the state named here, the boss gets `foe_state`, and the text `tell` is shown |
| `data_battle.json` | `phase_clip` in the fourth entry of a part of a boss | by phase, the clip the part rests in |
| `data_sounds.json` | fourth entry of `more_banks` | the sounds, loops and voices of `data_samples_4.json` |

Conditions know `cart.<map>/<cart>=<buffer>`: the buffer the cart was last
brought to, empty before its first ride. A plan writes a blank inside a value as
`~`: `when=tide.high~&~!flag.crossed`.

The rules of a battle tell these events as well: `sheets` (the sheets fly
back), `stamped` (the sheets are stamped), `audit` with `line` and `right`
(true when that line was the wrong one of the invoice), `after` with `tell`.
The act of a skill may carry `line`, the line of the invoice it stamps.

**Songs.** `sea sea_storm vault archive cart vault_fight golem`. `golem` has
three parts for the three parts of the battle. `map_sea` names `sea_storm` in
its list `songs`, as `map_bay` names the parts of `bay`: entries of
`[condition, song]`, of which the first that holds is played, else `song`.

**Sounds:** ambient `cart_roll drip`, sounds `cart_stop lever stamp seal_break
drip_cave lamp_catch paper_1 paper_2 paper_3 storm_gust`. They lie in
`data_samples_4.json`, with the voices of the eight persons.

## Chapter 5: Dragon Tooth Isle

Story and rules: `doc/design/bunny_rpg_chapter5.md`. All that stands above goes
on. The sample round (generators `gen_sprites_isle_*.jdb`, `gen_tiles_isle.jdb`
with `tkisle*.jdb`, `gen_songs_isle.jdb`) is the model for the rest.

**Ids.** npc and face: `captain` (the man he was), `cook lookout navigator`;
each of the three crew members has a stone twin `npc_<id>_stone` with the same
clips, of which `work` is the waking. Animal: `parrot` with `animal_parrot_stone`
(its `special` is the waking), `toucan turtle`. Foe: `monkey stoneparrot
vinesnake cococrab idol`. Boss in parts as the Golem: `foe_captain_arm_l`,
`foe_captain_arm_r`, `foe_captain_body`, `foe_captain_head`, each 64 x 64, clips
`idle attack special hurt down`; in `down` he stays on his feet and lets go.
Prop: `stonecaptain` (64, `idle`, `crack`), `tow_1 tow_2 tow_3` (the ship with
Kraki at the rope before it, as `ship_<n>`: `idle`, `sail`).

**Items of the chapter** (icons in a fifth sheet `icon_isle`): `treasure_map
flower coconut isle_soup rum_keg contract answer dragon_hat warm_iron
isle_tile`.

**Tile sets and maps.** `set_isle` with `set_isle_still.png` (the same tiles at
the same numbers, still and pale; it is the grey sheet of the maps of the
isle), `set_isle_rooms`; maps `map_calm` (`set_bay`), `map_isle`,
`map_isle_rooms`, `map_fight_isle`, `map_fight_temple`, `map_isle_sample`
(40 x 23). A map keeps to the eight layers the editor holds.

**Still and alive.** The isle is still while its grey lies on it: one `grey`
object with `id=isle` over the map, cleared by `flag clear_isle`. Smaller greys
(`id=<statue>`) lie round each statue and are cleared when it is woken. The
tune of the isle is two songs, `isle_still` and `isle`; the map names
`isle_still` as its song and `isle` in `songs` under `flag.clear_isle`. The
chapter names `grey_tracks` `[3]`: the lead, which is the only track of the
still form.

**Object types.**

| type | further props | What the game does |
|---|---|---|
| `statue` | `id`, `square` (a square of the chart, may be left out) | a figure of stone, drawn with the sheet `npc_<id>_stone`. Used with the item the map names as `wake_needs`, it plays the waking, sets `flag woke_<id>` and `flag clear_<id>`, adds one to the flag `woken` and fills its square; without the item the text `wake.no_flower` is shown. A talk named `woke_<id>` in `data_talk.json` follows. Woken, the object is a person with the sheet `npc_<id>` |
| `landmark` | `id`, `square` | used, it shows the text `mark.<id>`, sets `flag mark_<id>` and fills its square. It is the place paces are counted from |
| `dig` | as before, and `clue` (a clue of `data_world.json`) | one with `clue` is there only while `flag.clue_<clue>` holds |
| `current` | `dir` (`n e s w`), an area with `w` and `h` | carries the ship that way while it is inside, whatever is steered |
| `reef` | an area with `w` and `h` | a ship that touches it is set back to the last buoy it passed, or to where it came onto the map; the text `calm.back` is shown |
| `parrot` | `id` | an animal that keeps one word. Conditions know `parrot.<id>=<word>`; the step `teach <id> <word>` of a talk or scene sets it. While `flag.with_<id>` holds it follows the party |

**Paces.** `data_world.json` holds `clues`: by id `from` (a landmark), `dir`
(`n e s w`) and `paces`. A clue is known from `flag clue_<id>`. While the party
is nearer than 20 paces to the landmark of a known clue whose thing is not dug
up, the game shows the paces walked from it along `dir` and how far off that
line the party is; a pace is one cell. The thing lies `paces` cells from the
landmark and is found by its `dig` object as any other.

**The chart.** `data_world.json` holds `chart`: `item` (the item that opens
it, `treasure_map`), `cols`, `rows`, and `squares`: by id the `cell` `[col,
row]` on the chart, `text` (a text key for its name) and `box` `[col, row,
cols, rows]` on `map_isle`. A square is white until `flag square_<id>` holds; a
statue, a landmark or the step `flag square_<id>` fills it. The window shows
the grid, the filled squares with their names, the party's place when it
stands in a filled square, and the known clues as lines of text.

**Fields that come with chapter 5.**

| File | Field | Meaning |
|---|---|---|
| `data_world.json` | `calm` | where a map has currents or reefs: `tow`, the speed of the towed ship in pixels a second; `current`, the speed a current adds |
| | `maps.<map>.wake_needs` | the item a statue of the map is woken with; one is used up by each waking |
| | `clues`, `chart` | as above |
| `data_game.json` | `grey_tracks` of the chapter | `[3]` |
| `data_foes.json` | `gifts` | `from`, `items`, `power`: from the phase `from` on the foe takes no harm from blows. A skill of kind `give` hands over one of `items` that the party has; it leaves the bag for the battle and hurts the foe by its share `power` of the foe's life. After the battle the things are back, but for those named in `keeps` |
| | `phase_do.<phase>.each_round` | `state`, `turns`, `pick` (`next`): each round of the phase the foe puts the state on one heroine in turn |
| `data_sounds.json` | fifth entry of `more_banks` | the sounds, loops and voices of `data_samples_5.json`: `stone_crack`, `parrot`, the loop `waterfall` and what the lanes add |

The state `stone` skips the turn of who has it; the skill `wake` of Hasi ends
it. The rules of a battle tell these events as well: `gift` with `item`,
`stoned` with `hero`.

**Tests of the chapter** (section 10 of the concept). `test_story.jdb` has
helpers that go the game's own way: `Walk(door)` goes through a door by
walking into it, takes a step on the far side and checks that the map is still
the one arrived on; `Arrived()` checks that the party stands where it can be
and can move in at least one direction. Every door, pier, cast off and loaded
game of the chapter is checked with them. A picture is taken at every place
named under `behind` and with the party in every vehicle.
