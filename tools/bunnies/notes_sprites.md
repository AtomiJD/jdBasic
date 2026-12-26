# Notes on the figures of chapter 2

## The Grey Owl: five parts

The places of the parts, back to front, as the engine reads them (the same line
stands in `owl_parts.json`, from which the presentation picture and the check
read it):

```json
"owl":{"parts":[["body_b",-32,-59],["body_t",-32,-86],["wing_l",-74,-80],["wing_r",10,-80],["head",-32,-123]],"half":46,"high":120}
```

`dx, dy` is the upper left corner of the 64 x 64 frame, seen from the middle of
the feet: x to the right, y down. The feet stand on row 59 of `body_b`. The
sheet is `foe_owl_<part>`. `wing_l` is the wing on the left of the picture.
Folded she is about 86 pixels wide, with open wings 141.

| Clip | Pictures | Rate | Plays | Parts |
|---|---|---|---|---|
| `idle` | 4, held 4 2 4 1 steps | 4 | on and on | all |
| `attack` | 5, the blow is picture 2 | 9 | once | all |
| `special` | 6, the sounds fly from picture 3 on | 9 | once | all |
| `hurt` | 2, held 1 2 steps | 8 | once | all |
| `down` | 4, held 1 1 1 2 steps | 6 | once, stays on the last | all |
| `closed` | 2, held 2 2 steps | 2 | on and on | head |
| `turn` | 6 | 10 | once, then back to `idle` | head |
| `tired` | 3, held 4 2 1 steps | 4 | on and on | head |

- **Joints.** The breast ends in feathers that hang over the belly, the head in
  a ruff that hangs over the shawl, the wings cover the shoulders. The part
  below goes on behind. `check_sprites.jdb` tests, for every picture of a part
  against every picture of the next and also one pixel off in any direction:
  the upper edge of the belly never shows, no gap opens between breast and
  belly (24 pixels to each side of the middle) or below the head (16 to each
  side), and each wing always lies on the breast. The outer corners of the
  shawl and the wings against the belly are not tested, only looked at.
- **Eyes open or shut.** Shut eyes (`closed`) are large grey lids with a dark
  line and lashes below, open ones show orange, in `tired` too. In `idle` she
  blinks with one eye after the other and never shuts both. The last picture of
  `attack` has heavy lids: play `closed` after it.
- **Her head can turn** in `turn` while everything else plays `idle`. `idle`
  itself is the picture before the first and after the last one.
- **Colours.** Eyes are `pumpkin`, chain and frames are silver: no `gold` and no
  `mustard`, which belong to what can be trusted.

Small touches: one eye always blinks later than the other; violet shadows under
the eyes; spectacles pushed up on the forehead, tied with a ribbon and a bow
that is seen from behind; they slide down when she nods; a red pencil behind
the plume; one feather that no comb has tamed; plumes over the eyes that rise
in anger and droop when she is tired; the breast swells with her breath; the
fringe of the shawl and the tile on the chain swing late; a darn in pink wool;
the clasp with a stone of the wood; a key to the shelves; the tile glows when
she breathes in, when she throws sounds and when she sleeps; a paper tag on a
red thread at one wing, as if she had filed herself; ink on the feathers of the
other; wing tips that lift; feathers that come loose; a ring on one leg; pupils
that grow before she throws and shrink when she does; a yawn before she falls
asleep; sitting, her feet look out in front.

## Glimmer

`npc_glimmer` has the clips of all persons, `face_glimmer` the moods `neutral
happy angry surprised sad`. Glimmer floats: the tail ends a few rows above the
feet row, and
a soft shadow at the usual place shows the height. Glimmer is smaller than a
heroine. In `work` Glimmer lights a spark.

The heart is `gold`: the one warm yellow light that can be seen from the first
meeting on. It is small, so that a player has to look.

Small touches: the tip of the flame leans behind the way; two licks at the
sides stand up like hair and hang down in sorrow; two sparks follow and are a
little late; sparks from the tail go out before the ground; the heart beats;
fidgeting hands; a look aside; blinking; blushing; a plaster on the brow,
because somebody threw a pine cone; a scarf made of a leaf of last autumn whose
end flies; the light grows dim before the spark in `work` succeeds; tears in the
eyes when sad; a smile that asks whether it may stay.

## The mist shark

`foe_fogshark` has the clips of all foes and `fin`, four pictures that run on,
for the map. The fog bank belongs to the picture and stands on row 59; `fin`
brings only a small wake.

Small touches: half shut eyes; blinking; a stalk of grass to chew on; the rear
comes apart in ribbons of mist; streaks drift along the back; a small glow cap
has grown on the back; one tooth is missing; a nick in the fin; the side fin
lies on the fog like an arm on a counter; blushing; the fog rises where the
body goes through; a blow leaves holes that close again; in `special` it dives,
circles as a fin and jumps out laughing; when it is tired out the fin falls
over and the tongue hangs out.

## Persons of the wood

`npc_` and `face_` for `flunker unke puschel quabbel prickle badger owl` and the
choir `frog_a frog_b`. Clips as for all persons: `idle_down 4,
walk_down 4, walk_up 4, walk_left 4, walk_right 4, work 5, talk 4, idle_up 1,
idle_left 1, idle_right 1`. Portraits have `neutral happy angry sad`.

- **flunker**: a hat with a feather that is not his, half shut eyes, a painted
  beauty spot, waxed whiskers, silk at the neck, two silver watch chains, a price
  tag he forgot, a patch on one elbow, silver on his fingers, spats, a cane with
  a knob. From behind: two crossed fingers and a card in the pocket. He winks
  when he is happy. `work`: he opens his coat, a watch, a spoon and a key are
  inside. No warm yellow on him.
- **unke**: warts, fire belly, a dotted kerchief with a knot, toadstools as
  earrings, an apron with the stains of the week, a spoon and a sprig in the
  pocket, garlic at the belt, a fly swatter in the bow behind, heavy lids, a
  ladle she points with. `work`: she stirs a pot with bubbles, a fly comes by.
- **puschel**: a tail larger than himself with a letter lost in it, a cap with an
  acorn badge and a note, a pencil behind each ear, a nut in one cheek, a tooth,
  a jacket buttoned one hole too low, a bag that does not shut, two different
  socks, a thread round one finger. `work`: three letters fly round him.
- **quabbel**: a wig of curls, spectacles in front of the wrong part of the face,
  a ruff, a gown with facings, a tuning fork, a baton, a bow in the wig, a throat
  that swells. `work`: he conducts with shut eyes, notes fly.
- **frog_a, frog_b**: a bobble cap that slips over one eye, a song book whose page
  turns; a water lily, a triangle that rings. Surplices with coloured hem and
  bow. In `work` their throats swell in turn.
- **prickle**: leaves, a twig, berries and a soap bubble in his spines, mud on
  brow and cheek, a missing milk tooth, a towel as a cape, dungarees with one
  strap, a toy boat in the pocket, bare feet. `work`: he hides behind a fern
  leaf and looks through two holes.
- **badger**: the stripes of his sister, brows, a moustache, a pencil behind the
  ear, violet shadows, a nightcap and a gown with silver moons (stars on the small figure), a small lantern
  at the belt, checked slippers, a mug that steams. `work`: he drinks.
- **owl**: the Grey Owl in colour, small and sleepy: striped nightcap, the shawl
  with its darn, spectacles on the beak at last, a pressed flower in the frame on
  her chain, a pillow under one wing, felt slippers with pompons, lids that sink
  while she stands. `work`: she reads and falls asleep over it.

`npc_owl_sleep` has one clip, `sleep` (4 pictures, 2 a second, runs on): the owl
as a person asleep, low on the ground row, her head on the pillow in her wings,
rising and sinking by one row. The nest belongs to the map. It is a file of its
own because `npc_owl` has the 32 pictures the sprite editor can hold.

## Foes of the wood

26 pictures as for all foes and 4 of the clip that only one foe has: `wisp dim`,
`morel sleep`, `owlet sleep`, `bramble hold`; these run on. The blow of `attack`
lies in its third picture. The same file serves map and battle.

- **wisp**: a cold blue flame that floats and holds a friendly mask before its
  face. It lowers the mask to strike. A mended crack in the mask, a collar of
  dead leaves, a torn tail, stolen sparks that circle, frost that falls, violet
  shade, fingers of frost. In `special` it draws the sparks in. `dim`: dark
  violet, the mask has shut eyes and one spark is left. At the end only smoke
  and the cracked mask remain. No teal and no yellow, so it is not Glimmer.
- **morel**: a cap like a honeycomb that leans, small mushrooms and a leaf on it,
  a snail that crawls while it stands, violet shadows, a patch, moss at the foot,
  heavy lids. `special`: it holds its breath and spores come out. `sleep`: it
  snores with a wide mouth and a bubble.
- **owlet**: down, claws that are too large, a piece of egg on the head, a scarf,
  a felt mouse it takes along, breast feathers, tail, loose feathers. Grey, but
  with the orange eyes of the Grey Owl. `special`: it calls, rings fly.
- **bramble**: eyes in the dark of a knot, thorns, roots it walks on, a whip,
  berries, leaves, one red leaf, a flower that turns when it is beaten, a sock
  and a ribbon it has torn off somebody. `special`: vines come out of the ground.
  `hold`: two arms closed in front of it. Whoever is held stands about 16 pixels
  to the right of the middle of its picture.

## Animals of the wood

`idle move special`, 6 pictures each. Moth and bat fly and do not touch row 27.

- **moth**: eyes on the wings, comb antennae, a fur collar, dust of light;
  `special` is a ring in the air.
- **snail**: its house has a lit window, a door, a chimney with smoke and a leaf;
  the trail shines; `special`: it goes in.
- **bat**: scarf, a darn in one wing, blushing; `special`: it wraps itself up and
  peeps out.
- **dormouse**: a nutshell bed, pillow, a leaf as blanket, a bellflower as
  nightcap; `move`: it walks in its sleep with the pillow; `special`: it wakes
  for a moment.
- **deer**: moss and a small light in the antlers, spots, an ear and a tail that
  twitch; `special`: it eats.

## Things and icons of the wood

`prop_glowcap` (32) and `prop_bouncecap` (48) have `idle` 6 and `on` 8 pictures,
both run on; `prop_lantern` (32) has `idle` 8. `on` of the bounce cap starts
pressed down, so it is to be started with the hop; one round takes 0.67 s.

Touches: a small red tenant under the largest glow cap who looks out, a drop that
hangs at the brim and falls, two young caps, moss, grass, lights that rise and go
out, a stem that swells with light; the bounce cap sleeps until it is trodden on,
has a stem like a bellows, a ruff, a worn place on top, a young one and a snail
beside it, spores that jump; the lantern stands on a mossy stone, has a bar mended
with wire, a crack in the glass, a ribbon, a flame that moves, and a moth goes
round it. On the icons: a fin on the label of the rum, a bead on the string of the
tooth, the three caps in Unke's pot, a bitten corner and a seal with a heart on the
letter, a bee at the honey carrot, a flag in the tart.

`icon_wood` holds 20 pictures of 24 x 24 whose clips are named after the things
in `data_items.json`. The dishes show what `text_en.json` calls them: 1 glow
pancake, 2 honey carrot, 3 forest toast, 4 two-cap stew, 5 pirate's cough syrup
with a skull that has a cold, 6 carrot cake, 7 jam tart, 8 bilge jelly.
`second_tile` has the frame of `first_tile` and a night in it: moon, wood, a
pool and one warm star.

## Programs

| Program | Makes |
|---|---|
| `gen_sprites_owl.jdb` | the five parts |
| `gen_sprites_glimmer.jdb` | figure and portraits |
| `gen_sprites_fogshark.jdb` | the shark |
| `gen_sprites_figures.jdb` | `tmp/bunnies/samples/figures.png` from the finished files |
| `gen_sprites_woodfolk.jdb` | the persons of the wood |
| `gen_sprites_woodfoes.jdb` | wisp, morel, owlet, bramble |
| `gen_sprites_woodanimals.jdb` | moth, snail, bat, dormouse, deer |
| `gen_sprites_woodprops.jdb` | glow cap, bounce cap, lantern |
| `gen_sprites_woodicons.jdb` | `icon_wood` |
| `gen_sprites_figures_all.jdb` | `tmp/bunnies/samples/figures_all.png` from the finished files |
| `sprite_plume.jdb` | module: rows of feathers, round shading, long feathers |
| `sprite_stage.jdb` | module: puts finished sheets together on one picture |

# Notes on the figures of chapter 3

First samples: Kraki, Tentacle Toni and the Giant Crab.

## Kraki

`npc_kraki` has the clips of all persons and `hug` (5, plays once, 1 2 1 5 2
steps at 5 a second) and `caged` (4, runs on). The sprite editor holds 32
pictures, so clips share some: a walk is three pictures there and back, she
stands as in the middle of a walk, `talk` has two pictures of `idle_down`.
`face_kraki` has `neutral happy angry surprised sad`. `ally_kraki` (64, facing
left) has `idle` 4, `hug` 6, `ink` 5, `cheer` 4; `idle` and `cheer` run on.

- **hug**: the arms fly open in the second picture, close in the third and hold
  in the fourth (in `ally_kraki` in the fifth). Who is hugged is drawn before
  her at the same x, in the map 12 pixels higher, in battle 10, so that the face
  looks over her head and the arms lie round both sides.
- **caged**: she holds on to two bars, 14 pixels to the left and 15 to the right
  of her middle, at the height of her cheeks. The cage is not in the picture.
- **ink** leaves her mouth in the third picture and flies to the left.

Touches: two fins that hang like bunches of hair and lift when she is happy, a
gold starfish that holds one of them, lashes, freckles, light spots on the
crown, a hem like a skirt where the arms begin, a bracelet, bubbles when she
talks, three shells she juggles in `work`, bunches of weed in `cheer`.

## Tentacle Toni

`npc_toni` as all persons, `face_toni` with `neutral happy angry sad`. Whatever
he owns is tied to him: the skipper's cap has a cord under the chin, the
strongbox one to his belt. The life ring never comes off. Lids and brows hang
with worry, the moustache is two small tentacles. In `work` he holds out a
fish, cannot part with it and hugs it.

## The Giant Crab

Four parts and a rider, back to front, as the engine reads them (the same line
stands in `bigcrab_parts.json`):

```json
"bigcrab":{"parts":[["claw_l",-76,-59],["claw_r",12,-59],["body",-32,-62],["eyes",-32,-94]],"rider":["foe_toni_rider",-30,-100],"held":[54,-14],"half":60,"high":84}
```

- `parts` as with the owl: upper left corner of the 64 x 64 frame, seen from the
  middle of the feet. The feet stand on row 59 of the claws, which bring the
  three legs of their side.
- `rider`: sheet and place of Toni. He is drawn after `body` and before `eyes`,
  from the second part of the battle on. With him the boss is 100 high, without
  him 84.
- `held`: where the middle of the feet of a heroine lies whom `claw_r` holds,
  playing her clip `hurt`. She is drawn after `claw_l` and before `claw_r`.

| Clip | Pictures | Rate | Plays | Parts |
|---|---|---|---|---|
| `idle` | 4, held 4 2 4 1 steps | 4 | on and on | all |
| `attack` | 5, the blow is picture 2 | 9 | once | all |
| `special` | 6, claws and net come down in picture 3 | 9 | once | all |
| `hurt` | 2, held 1 2 steps | 8 | once | all |
| `down` | 4, held 1 1 1 2 steps | 6 | once, stays on the last | all |
| `hold` | 4, held 2 1 2 1 steps | 4 | on and on | claws |
| `open` | 3, held 1 2 1 steps | 8 | once, lets go | claws |

The parts sink and rise together, so all of them play the same clip from the
same moment; only a claw in `hold` or `open` goes with `idle` of the others.
`check_sprites.jdb` tests picture by picture, also one pixel off, that arms and
legs begin behind the shell, the stalks stand on it and the rider sits on it.

Touches: one claw is larger, the small one has a bandage; a rope round the shell
with an anchor, because Toni ties up what he does not want to lose; barnacles,
weed that swings, a crack mended with a plank; eyes that do not always agree; a
sulking mouth, foam in `special`, crosses in the eyes at the end. The rider
wears the tile of the bay on a cord and holds on to it when he is beaten.

| Program | Makes |
|---|---|
| `gen_sprites_bay_kraki.jdb` | `npc_kraki`, `face_kraki`, `ally_kraki` |
| `gen_sprites_bay_toni.jdb` | `npc_toni`, `face_toni`, `foe_toni_rider` |
| `gen_sprites_bay_crab.jdb` | the four parts |
| `gen_sprites_bay.jdb` | `tmp/bunnies/samples/bay_figures.png` from the finished files |

## Things of the bay

All are 64 x 64, the foot on row 59; all clips but `open` run on.

| Sheet | Clip | Pictures | Rate |
|---|---|---|---|
| `prop_boat` | `idle` | 8 | 5 |
| `prop_boat` | `sail` | 8 | 8 |
| `prop_tidebell` | `idle` | 8 | 5 |
| `prop_tidebell` | `on` | 8 | 10 |

- **Boat**: the bow is on the right. The heroine is drawn over it with her feet
  10 pixels higher, on the floor between far and near rim. Columns 18 to 41 are
  free above the rim; mast and sail stand before her at the bow. `idle` has no
  water in it, so it also lies on sand; `sail` brings its own.
- **Tide bell**: post on the left, bell on
  the right.

Touches: an eye at the bow that blinks in `idle`, a newer plank, a rope fender,
barnacles, a patch on the sail, a pennant; painted bands on the post that show
how high the water came, weed up to there, green salt on the brass, a gull that
is startled when the bell rings, a shell.

`gen_sprites_bay_props.jdb` makes the sheets of the things and, with `show`,
`tmp/bunnies/samples/bay_props.png`.

- **Buoy** (`prop_buoy`, `idle`, 8 pictures at 5): it bobs with its foam
  around it; the lamp shines in the first two pictures, the bell inside hangs
  straight.
- **Cage** (`prop_cage`, `idle` 8 at 5 with the door shut, `open` 5 at 8, once,
  stays open): the gaps between the bars are empty. Whoever sits inside is
  drawn first, at the same column and 4 pixels higher.

## Persons of the bay

`gen_sprites_bayfolk.jdb`; `npc_` with the clips of all persons, `face_` with
`neutral happy angry sad`.

| Id | Who | `work` |
|---|---|---|
| `britta` | heron, captain's cap, monocle, a list | puts red crosses on the list |
| `gerda` | walrus, two braids, three mugs in each hand | swings the mugs |
| `heinz` | hammerhead shark, leather apron with a flower | forges a horseshoe |
| `sailor_a` | tall otter, white beard, pipe | splices a rope |
| `sailor_b` | small tortoise, patch over one eye | plays the concertina |
| `sailor_c` | puffin under a yellow sou'wester | fishes a boot |
| `shellman` | raccoon, bowler, a tray with three shells | shuffles; a pearl shows in the first picture |
| `keeper_light` | anglerfish in a nightshirt, his own lamp is out | the lamp burns for one picture |

The three sailors sit in `idle_down` and `talk`, and `sailor_c` also shows his
legs hanging in `work`: the edge of the wall is 7 pixels above their soles, so
the feet of the object lie 7 pixels below the edge. All other clips stand.

## Foes of the bay

`gen_sprites_bayfoes.jdb`; the clips of all foes, blow in the third picture.

| Id | `special` |
|---|---|
| `crab` | takes the scallop from its back and holds it up as a shield |
| `jelly` | glows and gives shocks; it hovers in all clips |
| `gull` | takes a sack and flies up with it |
| `barnacle` | jumps and closes its feathers round somebody |
| `greysailor` | salutes; rings of grey go out |

The grey sailor stays on one picture nearly all the time; rows of him slip for
one step. He holds the lifted arm for a moment before he strikes.

## Animals of the bay

`gen_sprites_bayanimals.jdb`; clips `idle move special`, 6 each.

| Id | `special` |
|---|---|
| `gull` | cries and beats its wings |
| `crabling` | hides below its hat, the cap of a bottle |
| `seal` | balances a ball |
| `pelican` | a fish looks out of its pouch |
| `starfish` | waves and winks; in `idle` it opens one eye at the end |
| `fishcat` | eats the fish down to its bones |

## Effects and the flood

`gen_sprites_bayfx.jdb`. `fx_ink`, `fx_hug`, `fx_wave`, `fx_net` play once over
a body as all effects do.

- **`fx_flood`** is one piece of 64 columns, drawn ten times side by side with
  the same time. `play` goes on and on, 8 pictures at 7. The water stands at row
  8. Below the foam only glints are drawn; the colour of the deep is laid by the
  game.
- **`hero_swept`**, clips `vally` and `moehrchen`, 6 pictures at 6: the heroine
  lies in the water with her feet up, foot row 59, water line at row 50. She is
  made from `hurt` of the battle sheet; when that changes, make it again.

## Icons of the bay

`icon_bay`, 24, one clip for each of the 22 things of the chapter, made by
`gen_sprites_bayicons.jdb`.

`gen_sprites_bay_all.jdb cast` and `foes` put the finished files together as
`tmp/bunnies/samples/bay_cast.png` and `bay_foes.png`.

## The Paper Golem

Eight parts, back to front, as the engine reads them from `data_battle.json`:

```json
"golem":{"half":60,"high":120,"parts":[["arm_l",-88,-59],["arm_r",24,-59],["body_b",-32,-59],["body_t",-32,-97],["chest",-32,-97,{"phase":2}],["shoulder_l",-80,-100],["shoulder_r",16,-100],["head",-32,-125]]}
```

- `parts` as with the owl: upper left corner of the 64 x 64 frame, seen from the
  middle of the feet. The feet stand on row 59 of `body_b`.
- `chest`, the invoice, is drawn from the second part of the battle on. Its
  clip `letter` (4 pictures, held 4 2 4 1 steps, rate 4, on and on) is in the
  sheet; the part plays it in the third part of the battle (`phase_clip`).
- The idle pictures reach from -83 (a loose leaf; the fist ends at -58) to 58
  beside the middle of the feet and 114 up; all clips together from -83 to 86
  and 124 up.

All parts play `idle attack special hurt down` in step, with the pictures, rates
and steps of the Giant Crab.

## Bosses of parts in check_sprites.jdb

`check_sprites.jdb [folder] [what] [battle data]` takes the bosses and the
places of their parts from the battle data. For every boss with `parts`:

- every part has its sheet and can play `idle attack special hurt down`, the
  clip `rest` names for it and the clip of its `state_clip`;
- every picture of every clip, put together, holds at its joints: all parts
  whose frames lie over another are reached from the first over parts that
  share a pixel, also when one of the two lies one pixel off. A part with a clip
  the others lack plays it over each of their idle pictures. Parts that come
  with a later part of the battle are tested with and without;
- the idle pictures are one figure, no part more than one free pixel away, and
  stand on the line of the feet (lowest row 0 or -1);
- no picture reaches below the line of the feet;
- all pictures lie inside the battle picture of 640 x 360 at the place `boss`.

The quarters of the king have no joints, their frames lie side by side. What
only one boss has stays in `CheckJoints` (owl), `CheckCrab` and `CheckGolem`:
which part covers the edge of which.

# Notes on the figures of chapter 4

## Persons of the vaults

`gen_sprites_vault_folk.jdb`; `npc_` with the clips of all persons, `face_` with
`neutral happy angry sad`. A table (`looks`) says how each is built; `kind`
chooses the head, the paws and the tail.

| Id | Who | `work` |
|---|---|---|
| `auditor` | woodlouse, green shade, pince-nez, a sealed ledger | opens the book, lowers the quill and dares not |
| `clerk` | olm, pale, red gills, thick glasses, a pencil, an armful of files | a sheet finds its place in the box |
| `gatekeeper` | stag beetle, cap of the office, two rows of buttons, a stamp in each hand | stamps the form from the left, then from the right |
| `lampman` | fire salamander, a cap of flame colour, a pole with a wick | reaches up, the lamp goes on |
| `foreman` | mole, red helmet, moustache, waistcoat, the plan of the shift | reads the plan and points |
| `mole_a` | mole, leather helmet, blue dungarees, one carrot in the pocket, a pick | swings the pick |
| `mole_b` | brown mole, tin helmet, green dungarees with a patch, a shovel | digs and throws |
| `mechanic` | rat, goggles on the forehead, oily dungarees, a wrench | tightens a wheel of a cart |

Tools are not drawn in the views from behind.

## Animals of the vaults

`gen_sprites_vault_animals.jdb`; clips `idle move special`, 6 each.

| Id | `special` |
|---|---|
| `cavebat` | wakes, stretches a wing, yawns; `idle` sleeps head down, `move` flies |
| `glowworm` | its lamp flares |
| `pony` | eats a carrot from the ground |
| `mouse` | eats a form from the edge inward; `move` carries one off |
| `canary` | sings, and the lamp on its helmet is lit |

`bat` is the bat of Whisper Wood, so the one of the vaults is `cavebat`. The
checker lets only the ids of its list `flyers` leave row 27 in `idle`; for that
the sleeping bat hangs in a frame of pit props that stands on the ground
(`PERCH` in the generator).

## The mine cart

`gen_sprites_vault_cart.jdb`; `prop_cart`, 48 x 48, the wheels on row 43. It is
the stamp "Mine cart" of `set_vault` drawn again in the same tones, 13 rows
lower and 8 columns to the right, without the shadow on the ground. Clips:
 `idle` (1), `roll` (4, seen from its side, track west to
east), `roll_ns` (4, seen from its end), `ride` and `ride_ns` (4 each, the ears
of the three over the rim). The game draws `ride` or `ride_ns` in place of the
stamp while a cart runs with the party; a cart at rest is the stamp.

`gen_sprites_vault_all.jdb make [folder] [folk,animals,cart,golem]` runs the
generators of the chapter; `folk` puts persons, animals and cart together as a
picture.

## Icons of the vaults

`icon_vault`, 24, one clip for each of the 9 things of the chapter (`needle
taper malt gift_letter vault_tile miners_lamp seal_ring abacus captain_hat`),
made by `gen_sprites_vaulticons.jdb`. `vault_tile` has the frame of the other
tiles and a lit lamp in a gallery in it.

## The ship as it is sailed

`gen_sprites_vault_ship.jdb` makes `prop_ship_1` (sealing-wax red),
`prop_ship_2` (deep-sea blue) and `prop_ship_3` (seaweed green), the numbers
of the flag `ship_paint`. Frame, foot row and clips are those of `prop_boat`:
64 x 64, the foot on row 59, the bow on the right, `idle` 8 at 5 without
water, `sail` 8 at 8 with its own. The hull lies between columns 6 and 57, the
bowsprit ends at 62. The three look over the rail and belong to the picture,
so no heroine is drawn over it. `show` puts the sheets together beside the
boat.
