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

## Not done yet

The Studio half of `docs/adding-a-screen.md`. The Pet draws on plain black with stock fonts,
like the Assistant. It has no `pet_plate.png`, glass, theme fonts, `THEME_CAPS` entry or
`SCREEN_KEYS` row, and themes cannot rename or hide it.
