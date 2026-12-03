# Campaign perk design

A proposal for a much bigger perk list in Campaign mode.

There are two perks today, three ranks each:

| Perk | Effect | Prices |
|---|---|---|
| Health (Vigor below) | +1 starting and max HP per rank | 100 / 200 / 300 gold |
| Food | +200 starting food per rank | 75 / 150 / 225 gold |

They're bought between runs (`windows/game_mode.c`, `windows/mode_picker.c`). They're stored in
`campaign-bank.ini`, and `main.c` applies them after `init_player()`. The prices below
use the same scale.

## Starting kit

These are one-time additions to the pack in `init_player()` (`init.c`), the easiest to build.

| Perk | Ranks | Effect | Price |
|---|---|---|---|
| Packed Lunch | 2 | +1 food ration per rank | 50 / 100 |
| Better Mail | 2 | Ring mail becomes scale mail, then banded mail | 150 / 300 |
| Honed Mace | 2 | Mace +2/+2, then +3/+3 | 100 / 200 |
| Full Quiver | 2 | +15 arrows per rank | 50 / 100 |
| Sidearm | 1 | Start with 3 identified daggers to throw | 75 |
| Healer's Flask | 2 | 1, then 2, potions of healing, identified | 150 / 250 |
| Scholar's Satchel | 2 | 1, then 2, scrolls of identify, identified | 100 / 200 |
| Starting Purse | 3 | 50 / 100 / 150 gold in the pack | 60 / 120 / 180 |
| Wand Kit | 1 | A wand of magic missile, identified, 4 charges | 300 |
| Lucky Trinket | 1 | A random non-cursed ring, identified | 400 |

## Stats

These also apply at character creation.

| Perk | Ranks | Effect | Price |
|---|---|---|---|
| Vigor | 3 | +1 starting and max HP per rank (the existing Health perk) | 100 / 200 / 300 |
| Brawn | 2 | +1 Strength per rank, so 17, then 18 | 200 / 400 |
| Veteran | 2 | Start at experience level 2, then 3 | 250 / 500 |
| Thick Skin | 2 | +1 AC per rank, on top of armor | 200 / 400 |

## Knowledge

These mark item types as known at creation, after `init_names()`, `init_colors()`,
`init_stones()` and `init_materials()`.

| Perk | Ranks | Effect | Price |
|---|---|---|---|
| Apothecary | 2 | Healing known, then extra healing too | 100 / 150 |
| Scribe | 3 | Identify, then remove curse, then magic mapping known | 100 / 150 / 200 |
| Jeweler | 1 | Rings show "cursed" when picked up | 250 |
| Wandwright | 1 | One random wand type known | 150 |
| Appraiser | 1 | Armor and weapons show their enchantment when picked up | 300 |
| Trap Lore | 1 | Traps you find are named, no guessing | 75 |

## Survival rules

These change rules for the whole run. They're read from the profile when a run
starts or resumes. They hook into the daemons (hunger, regeneration), `search`,
the trap code and `fight.c`.

| Perk | Ranks | Effect | Price |
|---|---|---|---|
| Iron Stomach | 3 | Hunger 10% slower per rank | 100 / 200 / 300 |
| Fast Healer | 2 | HP regenerates faster | 150 / 300 |
| Keen Eye | 2 | Searching finds secret doors and traps more often | 100 / 200 |
| Light Step | 2 | 20% chance per rank to dodge a trap you step on | 150 / 300 |
| Antivenom | 1 | Poison can't drain Strength | 250 |
| Steady Hands | 2 | +1 to hit with thrown and fired weapons per rank | 100 / 200 |
| Grip | 1 | Your weapon can't be dropped or stolen, and rust from aquators is halved | 200 |
| Second Wind | 1 | Once per run, a killing blow leaves you at 1 HP instead | 600 |
| Iron Will | 1 | Shorter confusion and blindness | 200 |

## Exploration

These act when you arrive on a new level, in or after `new_level()`.

| Perk | Ranks | Effect | Price |
|---|---|---|---|
| Wayfinder | 1 | The stairs are marked when you arrive | 300 |
| Torch | 1 | Dark rooms show a 3x3 lit area around you | 250 |
| Uneasy Feeling | 1 | The level's monsters show for 3 turns when you arrive | 300 |
| Cartographer | 2 | 1, then 2, random rooms mapped when you arrive | 200 / 400 |
| Shortcut | 2 | Start on level 3, then level 5. Paid each run instead of once | 50 / 100 per run |

## Economy

These touch the bank and run payouts.

| Perk | Ranks | Effect | Price |
|---|---|---|---|
| Prospector | 3 | +10% gold from piles per rank | 150 / 300 / 450 |
| Insurance | 3 | Keep 15% / 30% / 45% more gold when you die | 100 / 200 / 300 |
| Interest | 2 | The bank grows 5% / 10% at the start of each run, up to a cap | 250 / 500 |
| Fence | 1 | Better prices for items sold at victory | 200 |

## Big unlocks

These are expensive and change how a run plays.

| Perk | Ranks | Effect | Price |
|---|---|---|---|
| Heirloom | 1 | Pick one item from your last death to start the next run with | 800 |
| Amulet Sense | 1 | Below level 20, the stairs glow and you sense which way the Amulet is | 600 |
| Hireling | 1 | Each run starts with 2 random identified scrolls and 2 potions | 500 |

## What building it needs

- **Profile format.** `Campaign1 bank health food active` is a fixed record. It
  would become `Campaign2` with one key per perk (`perk.brawn=1` and so on) in
  `campaign-bank.ini`. `Campaign1` files are still read once, so existing banks
  carry over.
- **Shop UI.** Two rows won't hold 40 perks. The picker needs category tabs, or
  a scrolling list with a one-line effect for each perk.
- **Run-wide perks.** The survival, exploration and economy perks change
  behaviour for the whole run, unlike HP and food, which apply once at
  creation. They need a `campaign_perk(id)` lookup the game calls. That works
  for resumed runs, since the profile is reloaded at startup. Perks are only
  bought between runs, so a run never sees them change partway.
- **Balance.** Veteran, Brawn, Second Wind and Wayfinder together would make the
  early game trivial. One option is a loadout limit: points spent on perks are
  owned for good, but only so many can be active in one run.

## Suggested first batch

Small changes in only a few places:

1. **Starting kit:** Packed Lunch, Better Mail, Honed Mace, Full Quiver, Sidearm,
   Healer's Flask and Scholar's Satchel, all in `init_player()`.
2. **Knowledge:** Apothecary, Scribe and Trap Lore, all set when the game starts.
3. **One hook each:** Iron Stomach in the hunger daemon, Keen Eye in `search()`,
   and Insurance in the campaign banking at death.
