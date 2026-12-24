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

## Programs

| Program | Makes |
|---|---|
| `gen_sprites_owl.jdb` | the five parts |
| `gen_sprites_glimmer.jdb` | figure and portraits |
| `gen_sprites_fogshark.jdb` | the shark |
| `gen_sprites_figures.jdb` | `tmp/bunnies/samples/figures.png` from the finished files |
| `sprite_plume.jdb` | module: rows of feathers, round shading, long feathers |
| `sprite_stage.jdb` | module: puts finished sheets together on one picture |
