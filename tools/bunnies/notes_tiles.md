# Notes: tiles and maps

## What the game needs to know

- **Object type `swap`**: tiles that are laid over the map while a condition
  holds. Props: `when` (a condition, `night` for the lit panes) or `state`
  (`open`, for the leaf of a door that is being walked through), `layer`,
  `cols`, `tiles` (numbers from 1 in reading order, 0 = leave as it is); the box
  of the object says where. Until the engine reads it, panes stay dark at night.
  `panes_<house>` and `leaf_<house>`, with `_roof` for the part in the roof.
  `mend_<c>_<r>` lays grass or water over a blank square when
  `flag.vale_saved` holds; until then the squares stay after the rescue.
- **Step sounds**: the names of groups and terrains stand in the notes of the
  set (`set_vale.json`, `set_rooms.json`), not in the map, and the editor does
  not keep them in a map. The engine has to take `groups` and `terrains` from
  the set.
- **Doors inside `map_rooms`**: mill -> `down_cellar1` -> `in_cellar1`,
  `down_cellar2` -> `in_cellar2`, `down_cellar3` (needs `flag.plates_done`) ->
  `in_cellar3`. Back: `mill_hatch`, `cellar1_end`, `cellar2_end`.
- **Goods in the shop**: spots `slot1` to `slot8` are the places on the two
  empty shelves behind the counter.
- **Props**: x, y is the middle at the foot. Assumed for `millwheel`, `windsail`
  and `bell`, whose turning point stands higher; move the object if a sprite
  sits wrong. `windsail`, `smoke_*` have `front=1`.
- **Texts still to be written**: `search.rune` (rune stone in the wood),
  `search.well` (the well), `search.hollow` (hollow tree), `search.tiles` (heap
  of stolen tiles).
- **Secrets**: the cave behind the firs below the cliff (chest), the islet in
  the pond, reached over the stepping stones (chest). A third small one: the
  hollow tree in the grey meadow.
- The far view and the far wall of the battle maps are ordinary tiles on
  `ground`, rows 0 to 9.

## Files

| File | What it does |
|---|---|
| `tk.jdb` | drawing kit: colours, shapes, 47 edge pieces, stamps, animations, writing |
| `tkpng.jdb` | reads and enlarges the PNG for the views |
| `tkplants.jdb`, `tkhouse.jdb`, `tkvillage.jdb`, `tkthings.jdb`, `tkfar.jdb` | pictures of the vale |
| `tkrooms.jdb`, `tkcellar.jdb` | pictures of the rooms |
| `gen_tiles_vale.jdb`, `gen_tiles_rooms.jdb`, `gen_tiles_menu.jdb` | write the sets |
| `gen_maps.jdb` | builds any map from its plan |
| `plan_map_*.json`, `plan_houses.json` | the plans |
| `gen_tiles_view.jdb`, `gen_maps_view.jdb` | contact sheets in `tmp/bunnies` |
| `check_tiles.jdb` | the check of sets and maps |

A module has the name of its file, so the kit files do not start with `gen_`.

## The language of a plan

`set`, `cols`, `rows`, `seed`; `order` is the order the terrains are laid in;
`variety` gives a terrain a mix for its full pieces. `steps` run from top to
bottom, each `verb what: place place ...`, in cells. `a/b/c` takes one by chance.

| Step | Place |
|---|---|
| `fill Mix` | c,r,w,h |
| `blob Terrain`, `hole Terrain` | middle, radii |
| `box Terrain`, `cut Terrain` | c,r,w,h |
| `line Terrain` | c0,r0,c1,r1 |
| `way Terrain width` | points |
| `lay` | lays all terrains |
| `high`, `cliffs`, `climb Stamp` | c,r,w,h; none; c, row of the edge |
| `wooded`, `glade`, `wood kinds` | c,r,w,h; middle, radii; c,r,w,h |
| `tree Stamp` | cell of the trunk |
| `house Stamp` | left column, lowest row |
| `put Stamp`, also `put_detail _ground _shade _above _roof` | left column, lowest row |
| `cross Stamp` | the same; makes the water under it a way |
| `flowers kinds` | middle, radii |
| `scatter kinds`, `float kinds` | c,r,w,h,number |
| `clear layer`, `block`, `shadow` | c,r,w,h |
| `room Floor/Wall/Top`, `exit Top` | c,r,w,h; c,r |
| `object type name` | c,r or c,r,w,h, then `key=value` |

In a value `~` is a blank and `@Small_crate` the first tile of that stamp. The
name `-` is numbered. `house` adds the door, smoke, lit panes and their lights
from `plan_houses.json`.

## Plan section 6, ticked off

[x] in the pictures or maps, [e] a matter of the engine, not checked here,
[ ] open.

Ground and plants
1. [x] four kinds of grass, path, cobbles, forest floor, mixed by weight
2. [x] 47-piece edges for every ground
3. [x] loose stones and blades along the edges
4. [e] grass that bends
5. [ ] grass that can be cut: no cut tile yet
6. [x] flowers in groups, thinning out at the rim
7. [ ] crowns that sway: not drawn, crowns stand still
8. [x] crowns of free trees lie on `roof` and fade over the player
9. [e] falling leaves; fallen petals lie under the cherry trees
10. [e] cloud shadows
11. [x] worn paths between the doors
12. [x] roots, mushrooms, molehills, fairy rings
13. [x] cliffs, two flights of stairs, a waterfall, a cave

Water
1. [x] four phases
2. [x] foam at the shore
3. [x] three depths: ford, water, deep water
4. [e] mirror of trees and figures
5. [e] glitter
6. [e] rings
7. [x] water lilies that rock, reeds that bend
8. [x] waterfall with spray
9. [e] current with leaves
10. [x] mill race and place for the wheel (the wheel is a sprite)
11. [e] fish that jump
12. [x] stepping stones, a jetty, a boat, a bridge

Houses and rooms
1. [x] each roof its own: twelve buildings
2. [x] chimneys with a `smoke_chimney` prop each
3. [x] lit panes as `swap` objects and a light for each window
4. [x] the shape of a cat behind the panes of cottage and cat house; no persons yet
5. [ ] signs that swing: signs hang still
6. [x] open leaf for each door, as `swap`
7. [x] flower boxes
8. [x] ivy, cracks, moss on the roofs
9. [x] washing line
10. [x] roofs on `roof`, they fade
11. [x] light falling through windows; the dust in it is for the engine
12. [ ] clocks that show game time: they show a fixed hour
13. [x] drawers, shelves, sacks and barrels that can be searched

Light and time of day
1. [e] five moods
2. [x] lanterns and torches with flickering lights
3. [x] fire, oven and torches give warm light
4. [x] glow at the fairy rings and the rune stone
5. [e] long shadows
6. [e] rays through crowns
7. [e] fireflies
8. [e] stars in the water
9. [e] lightning
10. [x] torches and cold green torches in the cellar
11. [e] mist
12. [e] colour returning; `set_vale_grey.png` has the same tiles in grey

# Whisper Wood (chapter 2)

State: a sample. `set_wood` with its grey twin and `map_wood_sample`, 48 x 32.

## Files

| File | What it does |
|---|---|
| `tkwood.jdb` | ground, path, thicket, water and their edges |
| `tkwoodtrees.jdb` | old trees, spruces, hollow tree, fallen wood, bushes |
| `tkwoodcaps.jdb` | mushrooms, from the house cap to the glow caps |
| `tkwoodthings.jdb` | ferns, brambles, small lights, stones, water plants, signpost, lantern |
| `gen_tiles_wood.jdb` | writes the set |
| `plan_map_wood_sample.json` | the plan of the sample |
| `gen_maps_glow.jdb` | a picture in true colours with the lights of the engine: `grey`, `dark`, `walls`, `under:c,r`, `size:w,h` |

## New steps of a plan

Plans without them give the same maps as before.

| Step | Place |
|---|---|
| `grove Terrain=kinds` | c,r,w,h: trees in staggered rows, where the terrain holds their crowns |
| `crown Stamp` | cell of the trunk: one tree |
| `stand Stamp` | left column, lowest row: a large thing whose upper part fades |
| `canopy` | lays all of these from the back to the front; comes after them |
| `tuck Terrain=kinds` | c,r,w,h,number: small stamps on a terrain that blocks |
| `shine color` | size and stamps, `_` for a blank: a light for each group of these stamps that none of this colour reaches; comes last |
| `smooth Terrain` | turns: takes away stubs and fills notches one cell wide; before `lay` |

A full piece of a terrain that blocks takes its mix from `variety` as well. Each
crown gets a number of its own in the layer `pieces`; where two crowns share a
cell it belongs to the one in front.

## What the game needs to know

- The thicket is the wall of the wood: dark leaves with a light rim. Lighter
  moss, litter, roots and the path can be walked on. The path is the brightest
  ground in the coloured and in the grey sheet.
- Gold is only in the lantern post, and `warm` is only its light.
- The picture is painted as night and needs no blue tint over it.
- `wood_grey.png` is shown without lights. The engine adds the lights over grey
  areas too; they would have to be left out there for the picture to be true.
- Terrains named as water: `Dark water`, `Deep dark water`, `Shallow water`.
- Lights in any view of 40 x 23 cells: 18 at most, 24 are allowed. The sample has
  77 roof pieces, and the engine makes one picture of each: to be watched when the
  map grows to 112 x 80.
- Text still to be written: `sign.wood_fork`.
- `Whispering stone, left` and `right` are a pair, for the hidden quest.

## Small touches

Ground
1. eight kinds of moss by weight, with cushions, twigs and a root at the surface
2. moonlit moss as a lighter ground with its own edge
3. leaf litter of overlapping leaves, violet among the brown
4. a floor of roots that joins from tile to tile
5. the path is dark at its rim and worn light in the middle, in a loose mesh
6. tongues of moss that grow over the rim of the path
7. loose crumbs of earth beside the path
8. footprints where people turn off
9. roots that cross the path
10. a snail track that shines
11. seven kinds of thicket, two with a sprig or a twig
12. a front of leaves and a light rim where the thicket ends

Plants
1. here and there knots in the bark that could be a face; most trees have none
2. moss climbs the trunks on the side of the light
3. beards of lichen hang from the crowns
4. roots run out from the trunks over the ground
5. shelf fungi on trunks, log and stump
6. trees further in have darker leaves
7. violet trees among the green ones
8. the house cap has a round window with a sill, a skirt and feet
9. drops of light fall from the gills
10. the bounce cap has rings, sinks and swells
11. night bells all hang to one side and swing
12. ferns with a dark side below, young ones still rolled up
13. somebody in the hollow tree, and eyes in the thicket that blink and look aside
14. a fairy ring between two stones that lean together

Water
1. four phases of long slow lines
2. a shore that shines turquoise
3. a dark bank with depth on the upper side
4. a deep middle with a loose edge
5. glints that come and go
6. small lights that drift under the surface
7. lily pads that rock
8. moon lilies with a shining flower
9. two kinds of reeds that bend, with pale heads
10. shallows with pebbles, for fords (in the set, not in the sample)
11. a mossy stepping stone with a moving ring (in the set, not in the sample)
12. an arm of the pool that runs on out of the picture

Light
1. glow caps breathe in six pictures, from the heart outwards
2. the caps of a troop breathe one after the other
3. spores rise from them
4. gills are brightest beside the stalk
5. the thin rim of a cap lets their light through
6. stalks are lit from above and darker below
7. spots on the caps have a light and a dark side and throw a shadow
8. sparks in the moss go on and off in turn
9. bells with a fringe that glows
10. signs on the whispering stones shine
11. one light object for each group, not for each plant, `breathe` for mushrooms
12. a second light under the house cap, so that it reaches the ground
13. the lantern stands where the path goes on beside the water

# Whisper Wood, the whole chapter

## Files of the chapter

- `gen_tiles_hollow.jdb` with `tkhollow.jdb` (floors, walls, stairs, lamps),
  `tkhollowthings.jdb` (furniture), `tkhollowfar.jdb` (shelves up to the moon):
  `set_hollow` and `set_hollow_grey.png`.
- `tkwoodplaces.jdb` (owl's tree, post tree, kitchen cap, burrow shop, market,
  lamp, finds) and `tkwoodfar.jdb` (distance of the battle) belong to `set_wood`.
- Plans: `plan_map_wood` 112 x 80, `plan_map_hollow` 80 x 48, `plan_map_fight_wood`
  and `plan_map_fight_owl` 40 x 23.

## More steps of a plan

- `draw Terrain: c,r,scale row row ...` a terrain as a picture of letters: `x` is
  terrain, `.` is not, each letter covers scale x scale cells (the maze).
- `clearway Terrain w: c,r c,r ...` takes a terrain away along a way of width w.
- `vary Path` after `lay`: straight edges take pieces of the mixes `Path, edge ...`.
- `roll Chance: n` goes on with this number of chance, so that a change above it does
  not move what is scattered below.
- `bundle` numbers crowns nobody can stand behind together, along a grid of 12 x 12.
- `object swap ... tiles=@Stamp_name` writes all tiles of a stamp.
- `when=` of an object takes `~` for a blank.

## What the game needs to know

- **Bounce cap**: `prop` with `id=bouncecap` and `to` = name of a spot in the same
  map. Five: a pair over the brook (`cap_brook_s`, `cap_brook_n`), a pair to the
  owl (`cap_owl_w`, `cap_owl_e`), and `cap_home`, one way from the owl to the hub.
- **Sleeping foes**: `sleep=1` with `roam=0`: morels, owlets.
- **Lamp**: the flag `lamp_covered` shows the swaps `lamp_cloth` (layer roof) and
  `lamp_picture` (layer detail), puts out `lamp_light` and lights `lamp_glow`.
  `old_lamp` is the `search` where the choice belongs. Nothing sets the flag yet.
- **Lights** `moths` = number of moths, `mirror` = pixels down to the reflection.
  `false1` and `false3` flicker and have neither: they are the false ones.
- **Letters** `letter1` to `letter5` are `search` with `item=letter`. The picture is a
  `swap` at the same place with `when=!taken.map_wood/letter1` and so on; the soup
  mushrooms and the two bottles (`search14`, `search15`) have the same.
- **Soup** `soup1` blue, `soup2` red, `soup3` poison, `search` in the same way.
- **Pot**: `search` with the name `pot` in `map_hollow`; it should open the menu
  for cooking. `hasi_letter` lies in the post counter.
- **Shop of the badger**: the goods stand on `goods1` to `goods8`. For that
  `data_world.json` needs `shelves` with `spots` = `goods` and `count` = 8.
- **Library**: `door_library` leads to the first floor, stairs `up_library2`,
  `up_library3`, back `down_library1`, `down_library2`. `area_nest` lies before the
  nest on the third floor, `area_owl` before the tree in the wood.
- **Choir**: spots `choir_a`, `choir_b` on the island beside `quabbel`.
- `out_vale` leads to `area_wood` in `map_vale`; `map_vale` has no door to the wood.
- `dormouse`, `bat`, `moth`, `snail`, `deer` are animals; `far=1` at the deer says
  that nobody has to be able to reach it.

## Texts that the two maps ask for

Signs: `wood_fork wood_edge wood_quiet wood_hollow wood_frogs wood_loop
wood_loop_south wood_owl wood_shark wood_choir library_quiet`. Finds: `letter1` to
`letter5`, `soup_blue soup_red soup_poison stone_a stone_b lamp trunk eyes stump caps
keg books bottle snail_house pot hasi_letter letter_holes nuts letters scales rum
basket cookbook rugs lanterns odd_goods catalogue sounds horn clock silent_jars
owl_desk owl_nest`. `check_tiles.jdb` prints those that are still missing.

## Small touches of the chapter

Places in the wood: 1 eyes between the letters of the post tree, 2 a letter that
fell short of the box, 3 a patch sewn on the kitchen cap, 4 moss on the cap, 5 smoke
from two chimneys, 6 four stalls with goods of their own, 7 strings of lights,
8 a rug laid out for nobody, 9 jars of light on sticks, 10 a board with a red fin,
11 a ring of tracks in the grass, 12 a nest of books on the owl's bough, 13 small
jars that hang from her crown.

Ways: 1 lanterns stand on true ways only, 2 a ring in the south-east that ends where
it began, with a stone that says so, 3 a ring through the hollow of the shark, 4 a
ring round the kitchen, 5 stepping stones over the pond's arm and to the island,
6 a letter in a dead end of the maze, 7 a chest in another, 8 one dark corner without
a lamp, 9 a secret way to the stones, 10 roots over the path, 11 berries in the
hedges, 12 path edges that differ.

Post: 1 no two holes filled alike, 2 somebody looks out of one, 3 a letter stuck in
the pipe, 4 ears behind the mountain of letters, 5 more nuts than letters, 6 nuts
lost on the floor, 7 sacks that smile, 8 a letter on the scales, 9 a map with a red
cross, 10 a horn on a red cord, 11 a drift of paper, 12 a lamp in each corner.

Kitchen: 1 soup that boils in four pictures, 2 steam in curls, 3 spices with eyes,
4 mushrooms and garlic on strings, 5 a skull on the rum, 6 a drop at the tap, 7 a
chair as wide as she is, 8 a stained cookery book, 9 foam in the tub, 10 puddles of
soup, 11 bowls on the floor, 12 moss on the wall, 13 the moon in both windows.

Night shop: 1 a clock with a moon, 2 a board with hours nobody understands, 3 a moon
in a pan of the scales, 4 lanterns that are all lit, 5 slippers in pairs, 6 roots
through the wall, 7 a shell in the earth, 8 horns on hooks, 9 two empty shelves for
the goods, 10 rolled rugs, 11 moons on the counter, 12 a candle on a crate.

Library: 1 sounds that move in their jars, 2 grey jars where they lie still, 3 more
of these on each floor, 4 clocks with a tied pendulum, 5 a board with a shut beak,
6 horns that listen, 7 a catalogue with one drawer open, 8 a globe of the moon, 9 a
bust with ears, 10 ladders on the shelves, 11 open jars and feathers higher up, 12 a
nest nobody has slept in, 13 moonlight on the floor.

Battles: 1 four depths of trees, 2 seventeen pairs of eyes, 3 two trunks with faces,
4 a string of lights, 5 beards of lichen, 6 the moon in haze, 7 glowing caps in two
depths, 8 shelves in steps up to the window, 9 jars on threads, 10 two ladders,
11 the crowns of the wood in the window, 12 two candles, 13 moonlight on the runner.

## Areas, animals, grey

- `grey_owl` (type `grey`) covers the tree of the owl; ids as in the vale.
  `map_hollow` has no grey area, `set_hollow_grey.png` waits for one.
- Persons `frog_a`, `frog_b` stand on `choir_a`, `choir_b`, two cells apart.
- `face` of a door is where somebody looks who steps out of it.
- `map_wood`, `map_hollow` and both battles need entries in `data_world.json`.

# Shell Bay (chapter 3)

The sample: `set_bay` with its grey twin and `map_bay_sample`, 60 x 40.

## Files

| File | What it does |
|---|---|
| `tkbay.jdb` | sand, slabs, planks, weed, tide pools, the sea and its shore, coping and wall of the quay |
| `tkbaythings.jdb` | pier, steps, posts, wreck, rocks, shells, goods of the quay |
| `tkbayplaces.jdb` | harbour office, smoke house, fish stall, foot of the lighthouse |
| `gen_tiles_bay.jdb` | writes the set |
| `plan_map_bay_sample.json` | the plan of the sample |

`gen_maps_view.jdb` knows the words `low` (without the tide), `grey` and `whole`:
`gen_maps_view.jdb map_bay_sample 2 0 0 bay_low low whole`. It shows the
pictures of finds that are not taken.

## The layer `tide` in a plan

Plans without these steps give the same maps as before.

| Step | Place |
|---|---|
| `tide Terrain` | c,r,w,h: high water of this terrain reaches these cells, and the map gets the layer `tide` |
| `blob Tide`, `hole Tide`, `box Tide`, `cut Tide` | as for a terrain: form the reach of high water, for example round a beach |
| `hard` | c,r,w,h: cells the water meets without a shore and does not cover, for a pier: its deck and the first row of its front |

- High land, the upper row of the wall below it and hard cells stay out of the
  tide by themselves. A wall is three rows high; two of them are under water at
  high water.
- The pieces are chosen as if the sea of low water and the tide were one water.
  Cells with the shore of low water get a tile of the tide as well, so that no
  white seam runs through open water. Those cells are water at both levels.
- What stands on the floor and has its upper part in `above` or `roof` rises out
  of high water by itself: wreck, large rocks, mooring posts. The water below it
  takes the tile `Sea water, at a thing` with a white seam.
- A mix named `<terrain>, open` is taken for the full pieces of that terrain.
- `houses` in a plan takes the place of `plan_houses.json` for that map.
- The editor takes eight layers. With `tide` a map has eight, so a map of the
  bay cannot have `pieces` as well: no `grove`, `crown`, `stand`, `canopy`.

## What the game needs to know

- The tiles of `tide` are in the list `solid` of the set. The walls of high water
  are those of all layers, the walls of low water those without `tide`.
- The boat goes on cells with a tile in `tide` and on the sea in `detail`: the
  pieces of the terrain `Sea water` and the tiles of its mixes. `Tide pool water`
  is shallow: feet go through it.
- `pier`: x, y is the cell where one stands, `face` the direction of the water.
  It is found 12 to 120 pixels further on. `pier_quay` has the front of the
  pier between, `pier_rock` is a step above the water.
- `bell_tide` is a `bell` with `id=tidebell`. There is no picture of it in the
  tiles; the engine draws the prop.
- `boat` is a `prop` before the pier. At low water it lies on the sand there.
- `find_quay` is a `search` with `when=tide.low`; `find_quay_picture` is its `swap`
  on `things` with `when=!taken.map_bay_sample/find_quay`, so the tide covers it.
- `harbour_master fish_seller sailor_1 sailor_2 shell_seeker rock_keeper` are
  spots for persons, all reached at both levels.
- Texts still to be written: `search.sea_glass search.anchor search.wreck
  search.tide_table`.

## Moving tiles

Water moves in four phases. Most of the open sea stands still: three of its six
tiles move, and they are chosen for about one cell in five. The shore moves.

| View of 40 x 23 cells with the most of them | Moving tiles |
|---|---|
| quay at low water | 86 |
| quay at high water | 264: 181 in `tide`, 83 in the layers below it |
| `map_wood`, for comparison | 488 |

At high water up to 777 cells of a view hold a tile of `tide`, moving or not. An
engine that leaves out what lies below an opaque tile of the tide saves some of
the others. `check_tiles.jdb` counts again and allows no more than the wood has.

The grey sheet has the same four phases. For a sea that stands still the engine
has to hold the first phase in grey places.

## Checks

- `check_tiles.jdb map_wood=tmp/bunnies/wrong.json` checks a file in place of a map.
- Nothing covers what can be taken, on every map. Two rules:
  - Strict, for a find with a picture of its own (a swap with `!taken.`): no tile of
    `above` or `roof` over any of its cells.
  - Softer, for a `search`, a `chest` and a `dig`: `above` and `roof` together hide
    less than half of the pixels of its cells. Exactly half fails. For a `search` the
    upper part of the searched thing itself does not count: the stamp whose solid
    cells lie in the box of the object or directly below it.
  - What fails is moved, or the thing over it is. A `search` with a thing of its own
    (barrel, sacks, beehives) moves together with that thing.
- Two levels: from `start` everything is reached at low water on foot and at high
  water on foot and by boat, except what carries `when=tide.low` or `tide.high`;
  what carries `tide.low` lies on cells of the tide; every pier has water before it.

## Small touches

Floor: 1 ripples that run on from tile to tile, 2 a rim of dried sand, 3 pools
with a dark bank, 4 weed combed one way, 5 shells, whole and broken, 6 mussels,
7 a starfish or two, 8 driftwood on the beach, 9 an anchor half in the sand.

Quay: 1 a green line where high water ends, 2 barnacles below it, 3 weed that
hangs from the joints, 4 lower steps green and wet, 5 iron ladders and rings,
6 bollards with a rope laid round them, 7 boards of the pier of unlike length,
8 a flag that hangs down without wind.

Houses: 1 a round window like a porthole, 2 a board with the tide, 3 a lifebuoy,
4 fish on a line under the eaves, 5 fish on ice, 6 nets with floats of cork,
7 crab pots.

Sea: 1 a white seam that runs up and falls back, 2 light shallow water behind it,
3 crests that swell and sink where they are, 4 a glint now and then, 5 foam round
wreck, rocks, posts and pier.

# Shell Bay, the whole chapter

`map_bay` 112 x 80, `map_bay_rooms` 80 x 48, `map_fight_bay` and
`map_fight_floor` 40 x 23, and a door from `map_wood`. `map_bay_sample` stays as
it is: the first part of `set_bay` has not changed.

## Files of the chapter

| File | What it does |
|---|---|
| `tkbaytown.jdb` | tavern, smithy, warehouse, its back door, two fisher houses, each with lit windows and an open door |
| `tkbayship.jdb` | the grey ship, boats, bell, bottle, nest, goods of the quay, signs, dunes, tent |
| `tkbayfar.jdb` | the two backgrounds of the battle grounds |
| `gen_tiles_bay.jdb` | writes `set_bay` and its grey twin |
| `tkbayrooms.jdb`, `gen_tiles_bay_rooms.jdb` | write `set_bay_rooms`, which has no grey twin |
| `plan_map_bay.json`, `plan_map_bay_rooms.json`, `plan_map_fight_bay.json`, `plan_map_fight_floor.json` | the plans |

## More keys of a plan

- `rolls`: `{"Terrain": n}`, the chance number at which the variety of a terrain
  begins. `map_wood` pins `Thicket` and `Bramble hedge` with it, so that the way to
  the bay leaves most of the other cells as they were.
- `lamps` of a house in `houses`: lit panes within so many cells share one light,
  3 when it is left out. The houses of the bay take 6 and 7, so that no view has
  more than 24 lights.

## What the game needs to know

- Boat only, `when=tide.high`: the deck of the ship, the back of the warehouse and
  the three islands with their piers. At low water the ship is entered on foot by
  `door_ship_low`. The headland with the lighthouse is reached on foot at
  low water, so its door, pier and keeper have no `when`.
- `in_warehouse` and `in_warehouse_back` are two ways into one room.
  `out_warehouse_back` and `out_ship` carry `when=tide.high`, `hatch` carries
  `when=tide.low`: nobody comes out where there is no way on.
- The deck of the ship is stood on at high water. At low water the hull is in the
  way and `under_ship` lies before it. The rope ladder is then the way in: `door_ship_low` at its foot and `out_ship_low` back to `foot_ship`, both with `when=tide.low`, so the hatch is reached.
- `area_den` is free floor in every cell at low water.
- The sheets are sixteen tiles wide, so the ship is made of a bow and a stern.

## Checks of the chapter

- The boat of the check lies where the boat of the game lies: a hull of 18 x 9
  pixels, 12 to 120 pixels from the pier, on water and not over a thing of the floor.
- A pier with `when=tide.high` is not reached on foot at low water.
- Every door of the bay has its other side, the hatch excepted.
- Each room of the bay reaches its own doors only.
- Busiest view of `map_bay`: 237 moving tiles at low water, 356 at high water.

# The vaults, the sample

`map_vault_sample` 48 x 32, `set_vault` with `set_vault_grey.png`: one screen of
the lamp hall with a track.

## Track

- The track is a layer of its own, `rails`, between `detail` and `things`. A
  map with a track has eight layers, so it has no `pieces`.
- A plan names it under `rails`: each entry is one run of cells, corner by
  corner, `"5,14 42,14"` or `"26,14 26,22 33,22"`. `gen_maps.jdb` lays it with
  the rest of the map: an end becomes a buffer, a cell with three sides a
  switch. `gen_maps_rails.jdb` runs `gen_maps.jdb`.
- Pieces are the stamps `Rail ew ns ne es sw nw nesw`, `Buffer n e s w` (the
  letter is the open side), `Switch <stem><through><branch> straight|turned`,
  and for the lever `Switch lever straight|turned`.
- Objects of the plan:

| type | props of the plan | props the generator adds |
|---|---|---|
| `buffer` | | |
| `switch` | `stem` (the side a cart comes from when it has a choice), `set` (`straight` or `turned`) | `sides` (stem, through, branch), `tiles` (straight, turned) |
| `lever` | `switch` (the name of its switch), `set` | `tiles` (straight, turned) |
| `cart` | `at` (the name of the buffer it stands at) | |

- A cart rests in the cell beside its buffer, on the open side. The party gets
  off in the free cell nearest to the one below it.

## Checks of the track

`check_tiles.jdb` runs them on every map with a layer `rails`:

- every piece joins a piece with the opposite side on each of its sides, and
  every tile of the layer is a piece of track;
- every switch object lies on a switch piece of its sides, has track on all
  three and carries the tiles of its two positions; every switch piece is an
  object;
- every lever names a switch;
- every cart stands at a buffer object, every buffer object lies on a buffer
  piece and every buffer piece is an object;
- from every buffer a cart gets to a buffer, with every setting of the
  switches it meets by the stem; the dead end is named with its cell and the
  setting, and so is a track that leads round and round or a buffer with no
  free cell to get off at.

The walk counts the ground a cart brings the party to: a cart that feet come
within 24 pixels of is taken to every buffer of its track, and the walk goes on
from where the party gets off. In `map_vault_sample` the east bank with
`find_buffer` is reached by cart only.

`check_tiles.jdb map_vault_sample=<file>` checks another file in place of the
map.

## The rooms of the Audit Vaults (`set_vault_rooms`)

`gen_tiles_vault_rooms.jdb` draws the set from four modules and writes
`set_vault_rooms.png` and `.json` (1024 tiles, no grey twin):

| Module | Holds |
| --- | --- |
| `tkvaultrooms.jdb` | floors, wall tops, the four walls, stairs, the ladder to the deck, porthole, hanging lamp, door mat and daylight |
| `tkvaultroomthings.jdb` | the furniture of the archive, the counting room and the gate house |
| `tkvaultship.jdb` | the insides of the ship |
| `tkvaultroomsfar.jdb` | the far view `Far shelves` (40 x 10) of the fight in the archive |

- Floors are mixes in the groups `Wood floors` (`Dark boards`, `Worn boards`,
  `Ship planks`) and `Stone floors` (`Hewn slabs`); the step sound comes from
  the word in the group name.
- A room is `room <floor>/<wall>/<top>`; the walls are `Wall, archive`,
  `Wall, counting room`, `Wall, gate house`, `Wall, ship`, the tops
  `Timber wall top`, `Rock wall top`, `Hull wall top`.
- Stamps for the wall: `Stairs up`, `Stairs down` and `Ladder to the deck`
  take `clear things` and `put_detail`; `Shelf ladder`, `Mouse hole`,
  `Notice board`, `Wage board`, `Slips on a line`, `Key board`, `Porthole`,
  `Oilskins`, `Galley shelf` and `Sea chart` are laid with `put` over the wall
  or a shelf, which stays solid below them; `Brass lamp` takes `put_above`.
- `Sea chart` shows the coast with one square left blank.
- Moving tiles: `Iron stove`, `Galley stove` (3 frames each).

`map_vault_rooms` (80 x 48) holds five rooms, each closed off from the others:

| Room | Cells c,r,w,h | Way in | Way out |
| --- | --- | --- | --- |
| Archive, ground floor | 0,0,30,17 | `in_archive` | `out_archive` to `map_vault`/`from_archive`, `stairs_up` |
| Archive, upper floor | 32,0,26,17 | `archive_up` | `stairs_down` to `archive_down` |
| Counting room | 60,0,20,15 | `in_counting` | `out_counting` to `map_vault`/`from_counting` |
| Gate house | 0,19,20,14 | `in_gatehouse` | `out_gatehouse` to `map_vault`/`from_gatehouse` |
| Ship | 22,19,36,13 | `in_ship` | `door_deck_bay` (`when=!flag.crossed`, to `map_bay`/`pier_quay`), `door_deck_vault` (`when=flag.crossed`, to `map_vault`/`from_ship`) |

The two doors of the ship lie on the same cells at the head of the ladder.

`map_fight_archive` uses this set, `map_fight_vault` uses `set_vault`. Both
keep rows 11 to 19 free; their lamps are `light` objects that burn from the
start.

## The sea map of chapter 4 (`map_sea`, on `set_bay`)

`set_bay` has one more group at its end, `Cliff of the vaults` (tiles 3457 to
3520, drawn by `tkbaycliff.jdb`). No tile before it moved; none of the new
tiles is solid or moves.

- `Sea cliff` (4 x 4) is a dark rock face that repeats in both directions;
  `Sea cliff, brow` (4 x 1) goes over it, `Sea cliff, foot` (4 x 1) under it,
  `Sea cliff, left end` (1 x 4), `Sea cliff, brow, left end` and
  `Sea cliff, foot, left end` close it on the west side.
- `Gate of the vaults` (4 x 4) is the sealed gate in the face,
  `Sea cliff, steps` (2 x 1) the stairs below it, `Cliff lamp` (1 x 2) a lamp
  on the rock.
- All of them are laid with `put`; the face is made a wall with `block`, and
  `clear solid` opens the steps.

`map_sea` (64 x 48) is sailed, never walked, apart from two landings. Its
water is one `draw Sea water` picture of 48 rows in `plan_map_sea.json`; no
water in it is narrower than four cells. The map has no tide layer.

| Leg | Cells c,r,w,h | Ends at |
| --- | --- | --- |
| 1, calm water | 0,0,13,48 | `buoy_1` 11,6 |
| 2, the storm begins | 13,0,17,48 | `buoy_2` 30,39 |
| 3, the heart | 30,28,19,20 | `buoy_3` 48.5,39 |
| 4, under the cliff | 50,23,14,25 | `buoy_4` 54.5,29, then `pier_cliff` 58.5,23 |

- The ship starts at `from_bay` (2.5,38). Every buoy is a `spot` in the middle
  of a gap of five cells; a `prop` with `id=buoy` and the name
  `buoy_<n>_float` stands on the same cell.
- `area_storm` (13,0,37,48, `id=storm`) lies over legs 2 and 3, `area_lee`
  (50,23,14,25, `id=lee`) over the still water under the cliff.
- `gust_1` to `gust_9` and `wave_1` to `wave_3` are boxes of cells with `dir`
  (`n`, `e`, `s`, `w`) and, for a gust, `force` in pixels a second (40 to 60).
  No gust reaches a buoy or blows against the edge of the map.
- `door_vault` (58,20,2,1) lies on the steps and leads to `map_vault` /
  `from_sea`. `pier_isle` (16,41) is the landing of the small island with
  `chest_isle`; the way to it leads against `gust_5`.
- The narrowest water of the course is four cells wide (rows 30 and 31,
  cols 0 to 3). The hull of the ship is 18 pixels wide.

## The mine of the Audit Vaults (`map_vault`)

`plan_map_vault.json` makes `map_vault.json` (112 x 80) on `set_vault`.

**Rock from open places.** `gen_maps` knows only how to raise rock (`fill
Rock`, `high`), so the plan names its caves instead: the key `open` holds the
boxes of all caves and passages, `closed` the pillars and notches inside
them. `tools/bunnies/gen_maps_rock.jdb map_vault` writes the two steps
`fill Rock:` and `high:` of the plan from them (every cell outside `open`,
and inside `closed`). After a change of a cave: `gen_maps_rock.jdb`, then `gen_maps`.
`cliffs` lays three rows of face under every edge of rock that looks south,
so the upper three rows of a box of `open` are wall, not floor.

**Tiles the mine added.** They stand after the group "Hall and office", so
the tiles of the first hall keep their numbers and `map_vault_sample.json`
comes out as before. None of them is solid and none moves: the list of solid
tiles and the animations of a set are written into every map made from it.
A thing made of them blocks through a `block:` step of the plan. Grounds:
"Cold floor", "Quay slabs". Stamps: the doors in the face ("Office door",
"Archive door", "Mole door, green/red"), "Open seal, lintel" and "Open seal,
way", what hangs on a face ("Icicles", "Tool rack", "Washing line", "Round
window, lit"), the village (table, bench, fire, well, beds, rug, hay, trough),
the cellar (vat, kegs, ice, frost), the shed (workbench, wheels, railing),
"Bat roost", stalagmites, paper ("Paper drift", "Heap of forms", "Red
runner" with its ends), the pier ("Ship at the pier", "Gangplank",
"Bollard"), "Brazier", "Candle", "Signpost".

**A seal.** The stamp "Sealed door" (2 x 3, all solid) stands in the face;
the object `seal` has the same box. Two swaps show it open when
`flag.seal_<id>` holds: "Open seal, way" on `things` for the two lower rows,
under the feet, and "Open seal, lintel" on `above` for the upper row, over
the heads.

**A lamp that is out.** `lamp lamp_N: c,r lit=0` on the foot of the stamp
"Mine lamp out", a `light lamp_N_light` two rows higher with
`when=flag.lamp_N`, and a swap `lamp_N_lit` of "Mine lamp light" on `above`
with the same `when`. A `grey` with `id=lamp_N` hides a find until then.

**The order of the mine.** pier - `seal_gate` - lamp hall, village, cellar -
`seal_a` - hall a - `seal_b` - hall b - `cart_bat` to the dock of hall a -
`lever_a` - `cart_shed` to the forecourt - `seal_c` - hall c - `seal_deep` -
the deepest hall. Water under a trestle is a wall on foot, so the east bank
of the lamp hall, the dock, the island and everything east of the stream of
hall a are reached by cart only.

**Checks.** `check_tiles.jdb` walks with all seals shut and so reaches the
pier only; `tmp/bunnies/vault_agent/verify.jdb open` walks seal by seal,
tries the eight settings of the three switches and writes a copy of the map
with the seals cleared for `check_tiles.jdb map_vault=<copy>`.
