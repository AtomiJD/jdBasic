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
