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
