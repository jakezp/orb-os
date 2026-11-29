# The Pet app

A small creature that lives on the Orb. It hatches from an egg, needs feeding, play, cleaning
and sleep, grows up twice if it is cared for, and after three days in its final form it can
leave happily, which lays the next egg. Neglect it for long enough and it wants to leave
unhappily instead.

| File | Role |
|---|---|
| `src/pet_rules.{h,cpp}` | The rules. Portable, no Arduino or LVGL. Host test: `tests/pet_rules_test.cpp` |
| `src/pet_store.{h,cpp}` | The one pet: minute clock, switched-off time, NVS, sounds |
| `src/pet_view.{h,cpp}` | The screen (`APP_PET`, lazy) |
| `src/pet_sprites.h` | The creatures, 16x16 pixel art drawn for this firmware |

## Where it comes from

The rules are TamaPoke's: <https://github.com/socquique/TamaPoke>, by Quique Tortosa and the
TamaPoke contributors, as carried in Lerxtwood/capsule-radar's `feature/tamapoke-merge`
branch. That copy is TamaPoke 1.2, which was MIT-licensed (TamaPoke moved to CC BY-NC-SA 4.0
after 1.21). The rules were re-implemented here from reading that code. No TamaPoke source
file was copied.

Not taken, and why:

- **The creatures.** TamaPoke raises Gen-1 Pokemon: the names and designs belong to Nintendo /
  Game Freak, and the animated art is PMD SpriteCollab's, under CC BY-NC 4.0. None of it can
  ship here. The three lines (Sparkit, Embertail, Cindermane; Sproutle, Fernback, Grovehorn;
  Bubbit, Splashfin, Tidecrest) are original, drawn in code, and need no SD card.
- **The Pokedex, rarity tiers, battle stats, genes, training, minigames, medals and
  nicknames.** Each needs its own screens, and several need text entry the knob cannot do
  well. The "raised" record and the rare colouring survive in a small form.
- **The sprite web installer, the plugged-in dim setting and the boot guard** from the
  capsule-radar port. They exist because that fork ran TamaPoke as a separate guest program.
  Here the Pet is an ordinary app in `app_shell`, and the Orb's own dimming applies.

## The rules

Four needs, 0 to 100: food, joy, energy, clean. Plus up to three poops and a weight.

- **Egg.** Warm it three times, or wait three minutes, and it hatches. Its spots are the
  colour of the line inside it.
- **Live minute** (the Pet app on screen): food -2, energy -1 (-2 if weight > 50), joy -1,
  and -2 more each for food < 30 and clean < 30. Clean falls 1 plus 4 per poop. A poop
  appears 15% of minutes while food > 40. A need at 10 or below counts a care mistake, at
  most once per 30 minutes.
- **Away minute** (any other app on screen): the same needs fall, but stop at 15. A poop
  every four hours. Six hours with a need on that floor counts one mistake. This is the one
  rule changed from TamaPoke, where the live rules run all the time and the food bar
  empties in under an hour. That suits a toy you hold. It does not suit one app out of
  several.
- **Asleep** (Lights off): energy +6 a minute; food and joy fall a point every two minutes
  and stop at 30 and 35, clean every three minutes down to 45. No mistakes, no neglect.
- **Switched off**: when the clock is known after boot, the time the Orb was off is applied
  with the away rules, capped at 14 days, with no mistakes and no neglect counted. It can
  hatch an egg. It never grows the pet up or ends a life.
- **Care.** Berry +25 food, or +35 food and +10 joy if it is the favourite (one of three,
  random per pet, found by trying). Treat +10 food, +12 joy, +12 weight. Play +25 joy,
  -10 energy, -5 food, -6 weight, refused below 10 energy. Clean removes the poops and sets
  clean to 100. Food at 100 refuses berries.
- **Growing up.** Level = 1 + age in hours. The first form grows at level 12, the second at
  30, one level later for each care mistake, and only with every need at 40 or more. It
  never happens on its own: "Grow up!" is offered and selected, and "Not yet" asks again at
  the next level.
- **Endings.** A final form aged three days offers "Say goodbye" ("Not yet" asks again a day
  later). An hour with every need at 0 while watched, or three days with no care at all,
  makes it want to leave: "Let it go" appears last in the list, and any care cancels it.
  Either ending plays for seven seconds and lays the next egg.
- **Streak and bond.** The first care of each local day moves a streak (days in a row),
  which is the owner's and survives from pet to pet. Bond rises with care, at most 8 a day.
  Both improve the next egg's odds of the rare colouring (1 in 48, 1 in 24 after a happy
  goodbye, never better than 1 in 8, halved after a runaway). Without a clock the streak
  does not move; nothing else needs one.

## Controls

The knob is never captured, so the rock and the bottom-edge swipe open the menu as on every
other screen.

- **Turn**: choose the action. The list depends on the state: just "Warm the egg" for an egg;
  "Lights on" and "Clean up" while asleep; otherwise three berries, treat, play, clean,
  lights, with "Grow up!" / "Say goodbye" and "Not yet" in front when offered and "Let it
  go" at the end when it wants to leave.
- **Push, or tap the screen**: do it. A tap is a push (`touch_input` through `input_router`).

## Storage

NVS namespace `orbpet`, kept apart from `capsuleradar` so the two can be reset separately.
Factory reset clears both.

| Key | Type | What |
|---|---|---|
| `state` | blob, 64 bytes | `pet::State`, versioned. A blob of another size or version, or one that fails `pet::valid`, is replaced by a new egg rather than repaired |
| `snd` | bool | Settings > Sound > Pet sounds, default on |

Writes (`pet::shouldSave`): never more than once a minute. After an action, the write waits
until a minute has passed since the last one. Ageing alone writes every ten minutes, so an
Orb left on the clock face writes 144 times a day. A power cut loses at most ten minutes
of state. The saved `seenEpoch` and `sinceSeenMin` then make sure the next boot applies
only the time not already counted. `/pet` reports `saves_since_boot`.

## Sound

Four cues in `audio.cpp` (`AUDIO_PET_*`): chirp, happy, fanfare, sad. They play at 40% of
the alert level, and only while the Pet app is on screen. They go through `audio_play()`,
so mute and night mode silence them with every other automatic sound (`quiet()`).
Settings > Sound > Pet sounds turns them off entirely.

## Web

Both routes are gated (`gated()` in main.cpp):

- `GET /pet`: the state as JSON.
- `/pet/set?sound=0|1`, `?act=warm|red|blue|green|treat|play|clean|light|evolve|stay|goodbye|letgo`,
  `?release=1`, `?newegg=1`. An `act` the pet is not offering right now answers 409.

## Memory

About 20 LVGL objects, built on first open and freed when `app_shell` evicts the screen.
The stage is one 300x170 RGB565 canvas, 102 KB in PSRAM, taken on enter and given back on
exit. Static RAM: about 0.4 KB. Flash: about 17 KB.

## Simulator

The same rules, store and screen, with the state in memory only. `SIM_SELFTEST=1` drives it
through `input_router`: enter, three pushes hatch, a turn changes the action, a berry feeds,
and ten hours away stop at the floor. `--petshot <prefix>` captures the egg, all nine forms,
a rare colouring, asleep with a mess, and a sad pet.

## Theming the Pet

THEME_CAPS 58. Everything below is optional and falls back on its own: a theme that ships none
of it gets the stock screen, pixel for pixel (black, stock Montserrat, the compiled creatures).
Every file goes in the theme folder, `/themes/<slug>/`, and every picture must be named in
theme.json's `"assets"` list or the firmware will not open it (`theme_style::hasAsset`).
The JSON file is read whether it is listed or not, like every other `*_style.json`.

### Files

| File | Size | Format | What it is |
|---|---|---|---|
| `pet_style.json` | under 8 KB | JSON | colours, layout, text, margins: keys below |
| `pet_plate.png` | 466x466 | opaque (alpha ignored) | the background, drawn centred behind everything |
| `pet_overlay.png` | 466x466 | RGBA | the glass, drawn centred over everything |
| `pet_ember.png` | cols x rows cells | RGBA sprite sheet | the ember line: Sparkit, Embertail, Cindermane |
| `pet_moss.png` | cols x rows cells | RGBA sprite sheet | the moss line: Sproutle, Fernback, Grovehorn |
| `pet_tide.png` | cols x rows cells | RGBA sprite sheet | the tide line: Bubbit, Splashfin, Tidecrest |
| `pet_egg.png` | cols x rows cells | RGBA sprite sheet | the egg |
| `pet_poop.png` | up to 64x64 | RGBA | one mess (up to three are drawn) |
| `pet_heart.png` | up to 64x64 | RGBA | the heart over a happy creature |
| `font_pet_title.bin` | | lv_font_conv binary | the name |
| `font_pet_sub.bin` | | lv_font_conv binary | the line under it |
| `font_pet_labels.bin` | | lv_font_conv binary | the four need labels |
| `font_pet_action.bin` | | lv_font_conv binary | the chosen action |
| `font_pet_pos.bin` | | lv_font_conv binary | "3 / 9" |
| `font_pet_status.bin` | | lv_font_conv binary | the status line |

Plates are decoded off the card on entry (about 430 ms and 424 KB of PSRAM for the plate,
636 KB for the glass) and given back on exit; they are not in the flash bake list. Fonts are
baked into flash at install like every other theme font, and are only read from there: the
desktop and browser simulators have no bake, so they draw the ladder size instead.

### The stage and the sprites

The creature lives on the stage, a 300x170 px window centred across the dial with its top at
`stageY` (default 88). With a plate, the stage shows the plate's own pixels behind the
creature, so it is a window onto the picture, not a box in front of it. Without one it is
filled with `bg`.

All sprite sheets share one cell size, `spriteCell` px square (default 16, 8 to 144). A cell
is drawn whole-pixel (nearest neighbour) at `spriteScale`, or when that is 0 at the largest
whole scale that keeps it within 144 px, the size the compiled art draws at: 16 draws at 9x,
24 at 6x, 32 and 36 at 4x, 48 at 3x, 72 at 2x, 144 at 1x. Pixel art should be drawn at the
cell size, not pre-scaled. Alpha is blended; fully transparent pixels are skipped.

**Anchor.** The bottom edge of the cell stands on the floor, `floorY` px above the stage's
bottom edge (default 4); the cell is centred across the stage. So draw each creature with its
feet on the bottom row of its cell and centred left to right. While it is happy it wanders
up to 60 px either side and is mirrored when it walks left, so draw it facing right. It bobs
3 px. Asleep, it is drawn at 40% brightness (do not darken the art yourself).

**A line's sheet, `pet_ember.png` / `pet_moss.png` / `pet_tide.png`.** Columns left to right,
rows top to bottom, cells `spriteCell` square, no gaps:

| | col 0 | col 1 | col 2 | col 3 |
|---|---|---|---|---|
| row 0 | first form | eyes shut | mouth open | sad |
| row 1 | second form | eyes shut | mouth open | sad |
| row 2 | third form | eyes shut | mouth open | sad |
| rows 3-5 | the same three, in the rare colouring (optional) | | | |

- Column 0 is required. Column 1 is used for a blink (about every 3.4 s) and while asleep,
  column 2 every other frame while eating, column 3 while it is sad. A sheet narrower than a
  column draws column 0 instead, so a one-column sheet (3 cells tall) is valid and simply
  never blinks.
- Rows 3-5 are used for a rare pet when the sheet is at least 6 rows tall; otherwise a rare
  pet wears the ordinary rows (the "rare colours" words still say so).
- Growing up flickers between the old row and the new one.
- Size: 4 columns x 6 rows at a 48 px cell is 192x288; at 144 px it is 576x864. A sheet may
  decode to at most 1600 KB (width x height x 3), or it is refused and the compiled art draws.
  Only the sheet of the line on the stage is held.

**The egg, `pet_egg.png`.** Columns are how many times it has been warmed (0, 1, 2, 3 or more:
draw the cracks into the art), rows are the line inside it (0 ember, 1 moss, 2 tide; the
compiled egg's spots hint at it). A one-row sheet serves every line; a sheet with fewer
columns uses its last column for anything beyond. Same anchor as the creature, no bob; it
wobbles 3 px once warmed.

**Props, `pet_poop.png` and `pet_heart.png`.** One picture each, at most 64x64, scaled up
whole-pixel by 32 / its longer side (at least 1x), so an 8x8 drawing lands at 32 px like the
compiled one. Messes sit on the floor (their bottom 2 px below the floor line) at 4 px from the
stage's left edge, 4 px from its right edge, and the third just right of the first. The heart
is centred 8 px in from the creature's right edge and 8 px below its top, and hops 4 px.

Each of these falls back separately: a theme may ship only `pet_tide.png` and the other two
lines, the egg and the props keep the compiled art.

### Text

Six slots, each with every control a line of text has elsewhere on the device. In
`pet_style.json` they sit under `"text"`: `title`, `sub`, `labels`, `action`, `pos`, `status`.

| Key | Type | Default | Clamp | Meaning |
|---|---|---|---|---|
| `show` | bool | true | | draw it at all |
| `x` | int | 233 | 0..466 | where it is anchored, screen px, read with `align` |
| `y` | int | per slot | 0..466 | the TOP of the line, screen px |
| `align` | int | 1 (labels 2) | 0..2 | 0 starts at x, 1 centred on x, 2 ends at x |
| `size` | int | per slot | the ladder | 12 14 16 18 20 22 24 26 28 32 36 40 44 48; anything else keeps the default. Ignored when the slot's font ships |
| `color` | hex int | per slot | | ink |
| `opa` | int | 255 | 0..255 | |
| `glow`, `glowColor` | int, hex int | 0, the ink | 0..20 | px of halo |
| `fmt` | string | per slot | 47 chars, ASCII | the words, with tokens |
| `bg`, `bgOpa`, `radius` | hex int, int, int | 0, 0, 4 | bgOpa 0..255, radius 0..40 | a pill behind the line (8 px across, 2 down) |
| `curved`, `curveR`, `arcDeg` | bool, int, number | false, 180, 0 | curveR 40..233 | lay the line on an arc of curveR px about the centre, centred on the clock angle arcDeg (0 = twelve). x/y/align are not read, and a curve drops the pill |
| `upper` | bool | false | | ALL CAPS |

Stock defaults, which are what the screen drew before it was themeable:

| Slot | y | size | colour | fmt | lines |
|---|---|---|---|---|---|
| `title` | 34 | 24 | 0xEDEFF2 | `{name}` | 1 |
| `sub` | 66 | 14 | 0x8A939D | `{sub}` | up to 2, box 320 |
| `labels` | (beside each bar) | 14 | 0x8A939D | `{need}` | 1, align 2 |
| `action` | 338 | 26 | 0xEDEFF2 | `{action}` | 1 |
| `pos` | 372 | 12 | 0x4A525B | `{pos}` | 1 |
| `status` | 392 | 16 | 0x8A939D | `{status}` | up to 3, box 280 |

The labels slot's x and y are not read: each label ends 8 px before its own bar (align 2),
or is centred / started on the same 58 px box with align 1 / 0, at the bar's row.

Tokens: `{name}` (the creature's name, or "Egg"), `{level}`, `{gen}` (generation),
`{streak}` (days in a row), `{sub}` (the whole stock line: "Lv 12  -  rare colours  -  4-day
streak", or "Generation 2" for an egg), `{action}` (the choice with its `<   >` when there is
more than one), `{act}` (the choice alone), `{pos}` ("3 / 9", empty when there is one),
`{status}` (the status line, including the transient messages), `{need}` (in `labels`: that
bar's entry in `needNames`). An unknown token draws nothing. Words from the file are folded
to ASCII (a curly quote becomes `?`), because the faces carry nothing else.

**Inside the glass.** Whenever the theme says anything about the Pet (a `pet_style.json`, a
plate, a glass or a face), every line is fitted to the room the round glass leaves at its own
height (`glass_text.h`: radius 176 when a plate or glass is up, 207 otherwise), narrowed by
any margins. A line that does not fit wraps if its slot allows lines, otherwise steps down
the ladder (stock face only, up to two rungs), and is cut at a word with "..." last. A line
above the stage stops at the stage. A curved line is held to 140 degrees of its circle.

That means the stock places do NOT all fit a themed glass: the title at 34 and the status at
392 sit in the bezel of a 176 px glass and come out as "...". A theme with a plate or glass
should state `y` for those (for example title 76, status curved at 170, as the test theme
does). The stock screen is left exactly as it was, unfitted.

A line with a glow or a curve is drawn on a full-dial text canvas through `curved_text` (636 KB
of PSRAM while the Pet is up, only if some line asks); everything else is an LVGL label.

### Everything else in `pet_style.json`

| Key | Type | Default | Clamp | Meaning |
|---|---|---|---|---|
| `bg` | hex int | 0x000000 | | the screen, and the stage when there is no plate |
| `stageY` | int | 88 | 0..296 | top of the 300x170 stage |
| `floorY` | int | 4 | 0..60 | feet, px above the stage's bottom |
| `spriteCell` | int | 16 | 8..144 | cell size of every sheet |
| `spriteScale` | int | 0 | 0..18 | 0 = auto (fits 144 px) |
| `barsShow` | bool | true | | the four need bars and their labels |
| `barsY` | int | 270 | 0..440 | the first row: bars' top at barsY+2, labels' top at barsY-2 |
| `barRowGap` | int | 30 | 10..80 | first row to second |
| `barColGap` | int | 160 | 0..300 | between the two columns' centres; each bar starts 7 px right of its column's centre |
| `barW`, `barH`, `barRadius` | int | 80, 10, 5 | 20..160, 2..30, 0..15 | |
| `barTrack` | hex int | 0x2A2E34 | | the empty part |
| `barHigh`, `barMid`, `barLow` | hex int | 0x58B868, 0xE8A23C, 0xE8503A | | a need at 50+, 25-49, under 25 |
| `needNames` | 4 strings | Food, Joy, Energy, Clean | 15 chars | the label words, in bar order (top left, top right, bottom left, bottom right) |
| `dotShow`, `dotY` | bool, int | true, 324 | dotY 0..452 | the berry's colour dot above the action (its colours are the game's and are not themeable: the words say "the red berry") |
| `marginLeft`, `marginRight`, `marginTop`, `marginBottom` | int | 0 | 0..200 | px in from each edge. 0 works it out from the glass; a stated left/right margin also replaces the sub (320) and status (280) boxes. Top raises nothing above it, bottom stops wrapping |

### Layer order, back to front

`bg`, `pet_plate.png`, the stage (backdrop, creature, props), the bars, the berry dot, the
labels, the text canvas, `pet_overlay.png`. Fixed: the plate is always at the back and the
glass always on top.

### Checking it

`--petshot <prefix>` (every form), `--pagesshot <prefix>` (egg, a day, a goodbye, a runaway,
fitted to the glass) and `--themeshot <prefix>` (the Pet beside every other app) all render the
active theme. `SIM_SELFTEST=1` checks that the layers the theme declares come up on entry and
are all given back on exit. `python3 tools/make_pet_test_theme.py` writes a small test theme
(tinted plate, glass, an ember sheet, a pet_style.json using a glow, a pill and a curve) into
the gitignored `sim/sdcard/themes/pet-test`.

## Not done yet

The Studio half of `docs/adding-a-screen.md`. The firmware reads everything above; Orb Studio
does not yet offer a Pet design surface, a `SCREEN_KEYS` row, a `CAPS_FEATURES` row for level
58, or the bake of `pet_style.json` and the sprite sheets, and themes still cannot rename or
hide the Pet. Studio's defaults for the surface must be the stock column of the tables above,
exactly.
