# Three Bunnies, chapter 5: Dragon Tooth Isle

Status: proposal of 2026-12-26, nothing agreed yet. Section 2 is fixed by the
plan and by the end of chapter 4; sections 3 to 9 are proposals; section 10
lists what the play-through of chapter 4 asks of this chapter; section 11 holds
the decisions that are open. It builds on `bunny_rpg_plan.md` and on the
concepts of chapters 2, 3 and 4.

## 1. In three sentences

The blank square with a tooth on Vally's map is an island where nothing is ever
lost: no bird leaves it, no waterfall falls, and the pirate captain who buried
his treasure there stands in his temple as a statue and guards every coin of
it. Vally has wanted a treasure island all her life, and here she meets the
captain she could become. In the captain's chest, where nothing gets lost, the
Baron has put a paper for safe keeping: Hasi's engagement contract.

**What is new to play:** the vale was walked, the wood was looked at and
listened to, the bay changed under the feet, the vaults were a machine that the
player set. The isle is read: a map with blank squares, landmarks, paces and
bearings tell where a way goes on and where to dig.

## 2. Decided: the frame of the chapter

From the plan, from the decisions of chapter 4 and from its end:

- Place: jungle and temple, tile set `set_isle`. Birds and waterfalls come
  back.
- The player looks for the treasure of Captain Dragon Tooth.
- Foe at the end: the Stone Captain.
- 1020 tiles are missing. The oldest book of the vaults says: "Tile five: to
  the island." No name, only a drawing of a tooth. Each keeper of a tile was
  given a false present by the Baron; this is the fifth.
- Hasi's engagement contract is found in this chapter.
- Kraki stays a helper as in chapters 3 and 4.
- The ship is Vally's, in the colour the player chose; the chart in the ship
  sets its course.
- The chapter is a pack of its own, `packs/bunnies5.pack`, and the first four
  packs do not grow.

## 3. Proposal: the story

1. **The blank square.** At the chart in the ship the square with the tooth
   can be chosen as a course now. Vally has carried this map since before
   chapter 1; it is the first time anybody asks her where she got it. She says
   she found it. In a bottle. That she bought.
2. **The calm.** Before the island the wind dies. The sea is like glass, the
   sail hangs, and Vally, who loves storms, has never been so unhappy. Kraki
   tows (see section 4, the crossing).
3. **The beach where nothing is lost.** An anchor of stone, a row boat of
   stone, footprints of stone. Birds sit in the trees and do not fly. The
   waterfall over the lagoon hangs in the air like glass. What the party lays
   down on this beach is still there when they come back, and so is everything
   anybody ever laid down here.
4. **The crew.** Captain Dragon Tooth's crew stand about the island as
   statues, each where he or she stood when the captain took the present: the
   cook at her pot, the lookout in his tree, the navigator over her half of the
   map. Hasi can wake one at a time (her gift: life). Each one woken knows one
   landmark and fills one blank square of the map.
5. **The false present.** The captain's tile came with the line "Whoever keeps
   it will never lose anything again." He has not lost a coin, a crew member or
   a day since. Nothing leaves the island, and nothing on it moves.
6. **Vally's mirror.** The captain is what she wants to be: a ship, a crew, a
   treasure, an island of her own. He kept all of it and has none of it. Her
   line to him is the turn of the chapter and comes from her own log book (the
   rule the player chose in chapter 4 is quoted here).
7. **The chest.** The treasure is real, and it is not his alone: the chest
   holds what others gave him to keep because nothing gets lost here. One of
   the papers has the seal of Baron Grey. It is a contract of engagement, and
   the bride has not signed. Hasi reads it aloud, corrects two spelling
   mistakes and signs nothing.
8. **The end.** The Stone Captain. Then the waterfall falls, the birds leave
   the trees all at once, the crew row out to a ship that floats again. 1019
   are missing. The captain's share of the treasure is a lump of iron that is
   still warm: it was forged where the next tile went.

**The played turn of the last battle** is Vally's and Hasi's together: the
captain turns one of the three to stone each round, Hasi wakes them, and Vally
has to give something away to hurt him (section 6).

## 4. Proposal: what is played

| Part | What the player does | Built on |
|---|---|---|
| The map | Vally's map is a window of its own: a grid of squares, most of them blank. A square is filled by a woken crew member, a landmark read or a place reached. The map shows where one has been and what is still white | new window, the journal map of the plan |
| Landmarks and paces | A clue names a landmark, a bearing and a number of paces ("from the skull rock nine paces towards the setting sun"). The game counts the paces from the landmark while the party walks; digging at the right place finds the thing | `dig` objects, a pace counter |
| Waking | Hasi wakes a statue. Each waking costs something that is found on the island (a living flower), so the order is the player's choice. A woken figure walks to the camp and can be asked again | Hasi's skill, `stands` in the world data |
| Parrots | A parrot repeats the last line it heard. Carried to another place it says that line there: the password of the temple gate, the cook's recipe, the wrong half of a rumour | a talk state per parrot |
| Heights | Rope bridges, vines to climb and a waterfall with a cave behind it. From above one sees landmarks that cannot be seen from the ground | doors between levels, the look-out of the plan |
| The crossing | The calm: no wind. Kraki tows the ship, the player steers past sleeping reefs and picks the current that carries. It is the opposite of the storm: slow, quiet, nothing pushes | the sea map and its buoys |

## 5. Proposal: places

| Map | What it is |
|---|---|
| `map_calm` | the sea before the island, the crossing |
| `map_isle` | beach, lagoon, jungle, the path up to the temple, the look-out |
| `map_isle_rooms` | the camp of the woken, the cave behind the waterfall, the temple and the treasure chamber, the inside of the ship as far as it differs |
| `map_fight_isle` | the battle grounds: jungle and temple |

The island has the shape of a tooth, seen on the map. Each map keeps to the
eight layers the map editor holds.

## 6. Proposal: foes and the last battle

| Foe | What it does |
|---|---|
| Thieving monkey | steals a thing and runs; beaten, it gives it back with one more |
| Stone parrot | repeats the last move used against it |
| Vine snake | binds |
| Coconut crab | throws from the palm, hard shell |
| Idol | a temple guard that only moves when nobody attacks it |
| The Stone Captain | three phases: he guards (every hit gives him armour), he keeps (each round one of the three turns to stone, Hasi wakes), he lets go |

The turn of the battle: the captain cannot be hurt by taking. In the second
phase the player picks one of Vally's own things to give him, and each gift
cracks the stone: what one gives away is the damage. The last gift is her map.

## 7. Proposal: side quests

| Quest | For whom | What happens |
|---|---|---|
| The cook's last soup | the woken cook | three things of the island for a pot that has stood for years; the soup is the healing thing of the chapter |
| The parrot who knows too much | a parrot | it repeats a secret of one of the three; whose, the player picks |
| Rum, buried | Vally | paces and bearings to a keg; the log book rule about rum is quoted |
| The inventory | Moehrchen | she books the treasure, coin by coin, and finds that it is one coin short: the tile |
| The lookout's eyes | the lookout | he has looked at one point of the horizon for years; from the look-out the player sees what |
| Kraki and the waterfall | Kraki | she wants to hug the waterfall; it works after the end |
| Hasi's answer | Hasi | after the contract: she writes an answer to the Baron. The player picks its last line; chapter 8 quotes it |

## 8. Proposal: what comes back and what is found

- After the end the waterfall falls, birds fly over the island and sing a line
  each in the island's tune, and the lagoon moves.
- Vally's thing of the chapter: the captain's hat that fits (the hat of
  chapter 4 was two sizes too big).
- The find for the album: the Baron's seal on the contract.
- The lead to chapter 6: the warm lump of iron with the mark of a forge.

## 9. Proposal: figures, tiles, music

- Figures: the Stone Captain as statue, as foe in parts like the Golem and as
  the man he was; cook, lookout, navigator, each as statue and woken; parrot,
  monkey, coconut crab, vine snake, idol; birds that sit and birds that fly.
- Tiles `set_isle`: sand, jungle floor, palm and giant leaf, vine, rope bridge,
  rock and cliff, the waterfall standing and falling, lagoon, temple stone with
  reliefs, pressure plate, stone door, treasure, the stone forms of things
  (anchor, boat, footprints).
- Music: the island's tune in two forms, still (one held instrument, no pulse)
  and alive (the same tune with birds and drums); the calm at sea; the temple;
  the battle of the Stone Captain; the sounds of stone cracking, a parrot, the
  waterfall as ambient.

## 10. What the play-through of chapter 4 asks of this chapter

Four defects of chapter 4 were found by playing and not by the test program,
because the test stepped around the game's own paths:

- A door was used by calling the door hook; who walked through stood in the
  door and was sent back. The test of this chapter goes through every door on
  foot, takes a step on the far side and is still there.
- The party was set on a place by the test; the game's own search for a free
  place put a ship on a reef. Every arrival of this chapter (door, pier, cast
  off, a loaded game) is checked for a place where the party can be and can
  move in at least one direction.
- What is drawn in front of what was judged by nobody. For every place where
  figures stand beside something tall, a picture is taken and looked at before
  the chapter is called done.
- A cart ran empty. Every vehicle is looked at with the party in it.

Kept from chapter 4: the game saves by itself at every step of the main quest;
a saved game for any step is made by the tool; every list is measured against
its window; the darkness or light of a new place is measured in the browser
before the rest is built.

## 11. Open decisions

1. **Whose chapter.** Proposal: Vally's, with Hasi's contract as the surprise
   at the chest. The other way round, Hasi's chapter with the waking in the
   middle, would move Vally's mirror to a side quest.
2. **The new way to play.** Proposal: the isle is read, with map, landmarks
   and paces (section 4). Less: only the map and the waking, no paces.
3. **The crossing.** Proposal: played, as the calm. The other choice: the
   chart sets the party down at the island without a sea map.
4. **Where the contract is found.** Proposal: in the captain's chest, before
   the last battle. The other choice: after it, as what the stone gives back.
5. **The false present.** Proposal: "Whoever keeps it will never lose anything
   again."
6. **The last battle.** Proposal: giving things away is the damage (section
   6), and the last gift is Vally's map. The things come back after the battle
   except the map, which is finished anyway.
7. **Hasi's answer to the Baron** as a side quest whose last line chapter 8
   quotes: yes or no.

## 12. Order of work

1. Main session: this concept, then the contract for the chapter.
2. Three lanes at the same time, one agent each, a sample from each: the Stone
   Captain as statue and as foe, a parrot and a crew member; one screen of
   beach, jungle and temple with the waterfall standing and falling; thirty
   seconds of the island's tune still and alive. The lanes write into folders
   of their own and leave the game as it is played alone.
3. A look at the samples together, the decisions of section 11, then the rest.
4. Main session: map window, paces, waking, quests, texts in both languages,
   the calm, the last battle.
5. The test program plays the chapter from start to end as section 10 says,
   also from a save of the end of chapter 4.
6. Walk through it together.
