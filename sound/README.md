# Rogue sound system

Sound effects, ambience and procedural music for the Windows build. The game
uses it (see "Integration" below), and it also builds and runs on its own.

## Layout

| File | Purpose |
|---|---|
| `sound.h` | Public API. The only header the game would include. |
| `sound.c` | Portable core: WAV loader, event table, ambience scheduler, live strikes, settings. |
| `mixer.c/.h` | Float mixer: voices (samples or live generators), effects/ambience/music buses, room reverb. |
| `dsp.c/.h` | DSP building blocks: one-pole, biquad filters and EQ, delay, reverb. |
| `sound_backend.h` | Contract between the mixer and a platform audio device. |
| `sound_win32.c` | waveOut device (winmm only, no third-party code). |
| `sound_null.c` | No-audio backend for the Unix curses build; every call is a no-op. |
| `modal.c/.h` | Small modal (physical-model) synth: struck strings, bars, marimba bars, drum heads, plates, bells, glass. |
| `music.c/.h` | Procedural background music, rendered in the mixer. |
| `vessel_bridge.cpp/.h` | C interface to the Vessel singing-bowl engine. |
| `vessel/` | The Vessel physical model (C++17), copied unchanged from the author's Rack module; see `vessel/README.md`. |
| `tools/gen_placeholders.c` | Synthesizes original placeholder WAVs for every event and ambience slot. |
| `tools/snd_demo.c` | Console test bench. **Plays audio out loud** (except `check`, `silent`, `musicwav` and `render`). |
| `tools/import_kenney.ps1` | Converts the two Kenney packs into `assets/kenney/`. |
| `assets/kenney/` | Real CC0 sounds for 16 events plus 2 ambience kinds (see below). |
| `assets/placeholder/` | Output of `gen_placeholders` (git-ignored; regenerate any time). Fills every gap. |

## Building and trying it

```powershell
cmake -S sound -B sound\build -G "Visual Studio 17 2022" -A x64
cmake --build sound\build --config Release
sound\build\Release\gen_placeholders.exe sound\assets\placeholder
sound\build\Release\snd_demo.exe sound\assets\placeholder check       # silent: lists what loaded
sound\build\Release\snd_demo.exe sound\assets\placeholder all         # every event once
sound\build\Release\snd_demo.exe sound\assets\placeholder fight       # overlapping combat
sound\build\Release\snd_demo.exe sound\assets\placeholder descend 15  # ambience tiers 1 -> 22
sound\build\Release\snd_demo.exe sound\assets\placeholder amb 18 60   # hold one depth
sound\build\Release\snd_demo.exe sound\assets\placeholder silent 60  # soak test at volume 0
sound\build\Release\snd_demo.exe musicwav music.wav 45                 # music for each depth -> WAV
sound\build\Release\snd_demo.exe render sound\assets\placeholder session.wav  # scripted game -> WAV
```

`musicwav` and `render` use no audio device and print the peak and RMS of
each part, so a change to the mix can be checked without listening.

(`cmake` here is the one that ships with Visual Studio; `build.ps1` shows how
to find it with `vswhere`.)

## How it fits together

```
game ── snd_play / snd_strike / snd_ambience ──► sound.c
                                                  │ starts voices, schedules ambience
                                                  ▼
          voices (sample or generator) ──► bus: effects ─┐
          ambience beds + one-shots    ──► bus: ambience ├─► bus gains ─► master ─► device
          music.c (own reverb)         ──► bus: music ───┘        ▲
                     every voice and bus can send ──► room reverb ┘
```

- **Voices** (`mixer.c`) are either a recorded sample, played back with
  pitch, or a **generator**: a function that synthesizes the sound while it
  plays (`snd_strike` uses one to ring a modal body live). Each voice has
  gain, pan, an optional lowpass (used for distance), a start delay, a
  priority and a send to the room reverb.
- **Buses:** effects, ambience and music. The volume sliders are the bus
  gains, and a gain change glides over 30 ms, so it never clicks.
  `mix_set_bus_gain(bus, gain, seconds)` is all that ducking would need.
- **Room reverb:** one shared reverb shaped by the space the player is in
  (see "Room acoustics" below). Game events send 25% to it (`event_send`).
  Ambient one-shots send 15–45%, more the farther away they sound, and the
  looping ambience beds 20%, so the room around them changes as the player
  moves. The music sends nothing. The send is taken after the bus gain, so a quiet bus also
  has quiet reverb.
- **DSP** (`dsp.c`): every block keeps its state in a struct, so there can
  be as many as needed. The blocks are one-pole lowpass and highpass;
  biquad lowpass, highpass, bandpass, notch, peak and shelves (RBJ); a
  damped feedback delay; the Freeverb-style reverb (used by the music); and
  `dsp_room`, the room reverb.
- **Music instruments** (`music.c`): the composer hands notes to
  instruments. Each instrument is a set of functions (reset, play, release,
  control, render), and each mood names which instruments it uses. The
  current ones are a pad with bass, struck modal voices, struck singing
  bowls and a rubbed (singing) bowl. A new instrument means writing those
  functions and adding one line to the mood table. Notes still start on the
  exact frame of their beat.

## Room acoustics

Every game sound rings in the room the player is standing in. Once a turn,
`room_acoustics()` (`rooms.c`) checks whether the hero's room has changed.
If it has, it calls `snd_room` with the kind of space (room, corridor or
maze) and the room's size in map cells.

`sound.c` turns that into a physical room:

- A cell is about 1.5 m wide and a row about 3 m deep.
- Ceilings are higher in wider rooms and on deeper levels.
- Corridors are long, low and rough; maze passages are short with many
  corners.
- Deeper stone absorbs less, so the same room rings longer further down.

From the room's volume V and surface S it derives:

- the **mean free path** 4V/S, which sets the reverb's size;
- **Sabine's decay time** 0.161·V / (S·a), where a is how much the walls
  absorb;
- a **pre-delay** from the nearest walls;
- a **high-frequency absorption** that darkens with size and depth.

Some examples:

| Space | Shallow (1–6) | Depths (21+) |
|---|---|---|
| maze passage | 1.6 m, 0.3 s | 1.6 m, 0.45 s |
| corridor | 1.7 m, 0.45 s | 1.7 m, 0.7 s |
| small room, 6×4 cells | 3.3 m, 0.95 s | 4.4 m, 2.2 s |
| room, 12×6 | 5.6 m, 1.6 s | 7.8 m, 3.9 s |
| hall, 25×7 | 8.5 m, 2.4 s | 11 m, 4 s (capped) |

The reverb (`dsp_room` in `dsp.c`) is a feedback delay network:

- eight delay lines, mixed through a Householder matrix;
- four allpass diffusers and a pre-delay in front;
- a lowpass in each loop for the walls' absorption;
- slow, different modulation on every line, so it never rings metallic.

Its size is the mean free path itself, and the line lengths follow it. A new
size **glides** over about a second, so stepping from a corridor into a hall
swells, and leaving shrinks back. The loop gains follow the moving lengths,
so the decay time holds steady while the size changes. Measured offline,
decay times land within about 5% of the target from 1.5 m to 12 m, and a
minute of violent glides stays bounded. It costs under 0.4% of one core.

## Live strikes in combat

Every blow that lands also rings what was hit, struck by what hit it. The
strike is a modal synth voice made on the spot and layered about 8 dB under
the recorded hit sound. `fight.c` works out the strike once `roll_em` says
the blow landed (`arm_hero_strike`, `arm_monster_strike`) and arms it with
`snd_arm_strike`. The next hit sound claims it:

- it starts with that sound and takes the same place in the combat stagger;
- it is dropped if that sound is dropped;
- a strike nothing claims within 250 ms, or that any other sound comes
  before, is thrown away.

| Who hits | What rings | How hard and loud |
|---|---|---|
| hero → monster | the monster's stuff: hide is a drum, lower for bigger beasts (bat ~180 Hz, troll ~63 Hz); dragon, jabberwock, snakes and medusa are scaled plates; the xeroc is a wooden bar; the flytrap a marimba bar; wraith and phantom ring like glass; the ice monster brighter glass | the weapon: fists soft (350 Hz mallet), mace heavy and blunt, swords and spear hard, dagger, dart and shuriken hardest and lighter; thrown odds and ends medium |
| monster → hero | the armour: leather a dull thump, ring and chain mail a bright jangle, scale and banded mail a ring, splint a bar, plate mail a deep long ring; none is flesh | the monster: bigger beasts hit heavier and duller; scaled ones with claws; ghosts and the ice monster a soft touch |

A critical hit strikes 30% harder and 40% louder. Tuning lives in two
tables in `fight.c` (`mon_stuff`, the weapon and armour tables) and in
`STRIKE_LAYER` in `sound.c`.

## API

```c
snd_init("sounds");          /* load assets, open device; returns 0 if no audio */
snd_play(SND_PLAYER_HIT);    /* fire-and-forget */
snd_ambience(level);         /* call on every level change; 0 = fade out */
snd_set_volume(80);          /* master, 0..100 */
snd_set_ambience_volume(60); /* ambience relative to master */
snd_set_enabled(0);          /* mute */
snd_strike(SND_BODY_PLATE, 440, 0.6f, 5000, 0.5f, -30);  /* a live hit: body, Hz,
                                decay s, mallet hardness Hz, level, pan */
snd_room(SND_SPACE_ROOM, 12, 6);  /* where the player stands: the reverb follows */
snd_arm_strike(SND_BODY_DRUM, 120, 0.2f, 1500, 0.8f);  /* rides on the next hit sound */
snd_set_music_depth(SND_DEPTH_ABYSS);  /* hold one mood; SND_DEPTH_AUTO follows depth */
snd_threat(monsters_in_sight);         /* once a turn: holds the fight music */
snd_shutdown();

snd_init_offline("sounds");  /* tools and tests: no device... */
snd_render(buf, frames);     /* ...pull the mix yourself; time follows the frames */
```

Every call is safe if `snd_init` failed, so the game never has to check.

### Behaviour built into the mixer

- **24 voices**, software mixed in float at 44.1 kHz stereo. When all are busy, a new
  sound steals the lowest-priority voice (ambience is lowest; death/win highest).
- **Variants:** `player_hit.wav`, `player_hit_1.wav` .. `player_hit_8.wav` all
  load as alternatives. One is picked at random, never the same one twice in a row.
- **Pitch jitter** (a few percent) on combat sounds, so long fights don't machine-gun.
- **Rate limit** per event (e.g. 40 ms for hits), so a burst of identical
  events in one turn plays once.
- **Soft limit** on the output: nothing changes below 3/4 of full scale,
  and above that a tanh knee bends peaks under full scale instead of
  clipping. Only a pile-up (several blows at once over the music) reaches it.
- Any WAV loads: PCM 8/16/24/32-bit or float, mono or stereo, any sample rate.
  Files are converted on load. **OGG/MP3 are not supported**, so convert those first
  (see the asset notes).

## Events and file names

| File stem | When |
|---|---|
| `player_hit`, `player_crit`, `player_miss` | you attack |
| `monster_hit`, `monster_miss` | a monster attacks you |
| `monster_die` | you kill something |
| `throw` | you throw something by hand (dagger, dart, spear) |
| `shoot` | you fire an arrow from a wielded bow (placeholder twang: no bow in the Kenney packs) |
| `missile_hit`, `missile_miss` | a thrown/fired missile strikes a monster, or misses / hits a wall |
| `pickup`, `gold`, `drop` | items |
| `equip`, `unequip` | armor / weapon / rings |
| `quaff`, `read`, `zap`, `eat` | using items |
| `stairs`, `door`, `secret`, `trap`, `teleport` | world |
| `level_up`, `death`, `win` | milestones |

A missing file just means that event is silent.

## Ambience

Ambience runs on the audio thread in real time, because Rogue blocks while
waiting for a key and turns don't advance while you sit still.

It has two layers:

1. **Bed:** a long seamless loop per tier (`amb_bed_shallow/deep/abyss/depths.wav`).
   Changing tier crossfades over 3 s.
2. **One-shots** at random intervals: `amb_drip`, `amb_gust`, `amb_rumble`,
   `amb_creak`, `amb_stone`, `amb_eerie` (each with `_1.._8` variants).
   Each one is placed somewhere in the cave:
   - a random **distance**, biased towards far. Far sounds are quieter,
     low-pass filtered (from 12 kHz near down to about 700 Hz far) and
     narrower in the stereo field;
   - a random **pitch** within a per-kind range (±12–25%) and a random pan;
   - **clusters** for drips, pebbles and creaks: 2–4 repeats from the same spot;
   - **echoes** (more likely and longer deeper down): delayed, quieter,
     darker copies from the opposite side;
   - the same kind never plays twice in a row, and some gaps are long
     **lulls** (2.5× as long).

   The per-tier and per-kind numbers are the `tiers[]` and `kind_info[]`
   tables in `sound.c`.

| Tier | Levels | Bed | One-shot mix | Gap between one-shots | Echo chance |
|---|---|---|---|---|---|
| shallow | 1-6 | airy, no drone | mostly drips, some pebbles | 7-20 s | 30% |
| deep | 7-13 | darker, faint drone | mostly drips, pebbles, the odd gust | 8-22 s | 45% |
| abyss | 14-20 | low drone | rumbles, creaks, drips, some eerie, the odd gust | 9-25 s | 55% |
| depths | 21+ | lowest, loudest drone | rumbles and eerie moans, the odd drip | 10-28 s | 65% |

**Drips** are water drops falling into a pool, made by `gen_placeholders`
from a bubble model (after van den Doel, "Physically based models for liquid
sounds", 2005): a faint tick as the drop hits, then the bubble it traps rings
with a pitch that rises as it dies away, a "plink" of 50-140 ms. Bigger drops
are lower "plops", and some drops trap a second, smaller bubble. They are
placed no further than about half the cave's range, so the plink isn't
filtered away, and the game adds the cave's echoes.

**Wind** is kept low: gusts are rare in every tier, and the beds' noise (the
air moving) is 5 dB under what it was, with the deeper beds' drones as they
were. That noise swells only gently, about 2 dB over the 20 s loop; it used
to rise and fall by about 7 dB every few seconds, which read as a constant
whoosh. And the bed isn't always on: it fades in over 8 s, holds for 20-45 s,
fades out over 10 s and is gone for 15-40 s, so stretches of plain silence
(drips and pebbles aside) come between the wind. A new game starts it fading
in; a tier crossfade carries on inside the envelope.

## Physically modelled sounds

`modal.c` rings a struck object as a bank of decaying resonators ("modes"),
one per partial, tuned to that object's textbook frequency ratios: harmonic
for a string; 1 : 2.76 : 5.40 ... for a free bar; 1 : 4 : 10 for a marimba
bar; the Bessel-function zeros for a round drum head; (p, q) modes for a
plate; and typical bell and wine-glass partials. Three things shape the
sound beyond the material:

- **strike position:** each mode is weighted by its mode shape at the strike point;
- **tone:** higher modes die faster (`decay / ratio^tone`), which makes wood sound woody;
- **mallet hardness:** the strike is an impulse smoothed by a lowpass, so a
  soft mallet barely excites the upper modes.

Any signal can excite the resonators. `gen_placeholders` rubs noise into
glass for `amb_eerie` and thumps a big membrane for `amb_rumble`.

The ideas follow modal synthesizers such as the Plonk module (a resonator
bank, strike-position gains, frequency-dependent damping, a lowpassed mallet
pulse). No code or tables from it are used: the ratios and shapes here come
from the physics.

The placeholders for events that no recorded pack covers are modal now:
`quaff` (glass clink and gulps), `zap` (noise rung through a thin plate),
`secret` (two hollow knocks and a glint), `teleport` (a rising glass run),
`level_up` and `win` (marimba, then a bell), `death` (a low bell tolling twice
over a drum).

## Music

`music.c` composes and plays music in the mixer, following the ambience tier:

| Tier | Mode | Tempo | Melody | Struck bowls | Singing bowl | Drum | Feel |
|---|---|---|---|---|---|---|---|
| shallow | D dorian | 76 bpm | marimba | metal, wood mallet | metal | `B.gtS.T.B.t.S.gt`, 196 Hz | most active |
| deep | A aeolian | 62 bpm | soft bars | metal, suede mallet | metal | `B..t..T.B..g.TT.`, 165 Hz | calmer |
| abyss | E phrygian | 52 bpm | crystal bowls | crystal, wood mallet | crystal | `B.....g.Bb....T.`, 131 Hz | long chords, sparse |
| depths | C locrian | 44 bpm | metal bowls | metal, felt mallet | metal | `Bb......B.......`, 98 Hz | very sparse, low |

The **drum** is a skin drum played by hand, synthesized for the purpose:
the head's first six modes plus the shell's low air resonance, each a
decaying sine, all starting a little sharp and sagging as the skin
settles; and a short burst of filtered noise for the hand. Its strokes:

- `B` **bass**: the palm in the middle, mostly the shell's low boom;
- `T` **tone**: the fingers at the edge, the head ringing open at its pitch;
- `S` **slap**: the fingers snapping the edge, a bright crack;
- `g` **ghost**: a muffled tap with the hand resting on the head, played
  half the time;
- lower case plays a stroke softly, and `.` is a rest.

A pattern is one bar of sixteenths. A hand plays it: the off-beat
sixteenths swing a little late, each stroke lands a few ms off the grid,
the two hands sit slightly apart in the stereo field, the velocity and the
pitch drift a little, and a slap sometimes gets a flam. On the bar before
a chord change, half the time a fill replaces the last beat (`tTSS` near
the surface, none in the depths). It sends little to the music's reverb,
so it stays dry and close. Its hits peak about as high as the rest of the
music's,
and it costs about 0.3% of one core.

The **Music depth** option holds one of these moods on every level instead
(see In-game settings).

### Music style: Gritty

A second, grittier industrial soundtrack (`SND_STYLE_GRITTY`, toggled via
**Music style** in the options menu) parallels all five moods with darker,
heavier synthesis, syncopated riff motifs, and iron percussion:

| Tier | Mode | Tempo | Lead (`glead_inst`) | Bells (`struck_inst`) | Kit (`ikit_inst`) | Feel |
|---|---|---|---|---|---|---|
| title | D phrygian | 78 bpm | FM metallic clang | iron plate | `B.....g.b...S.g.` | brooding pulse + sub-pedal, 25% glitch |
| shallow | D dorian | 94 bpm | acid saw + sub-square | iron plate | `B..gS..gB.b.S.tT` | driving dark industrial |
| deep | A aeolian | 82 bpm | detuned fuzz saw | iron plate | `B..tS..bB.g.S.t.` | heavy industrial stomp |
| abyss | E phrygian | 68 bpm | FM metallic clang | iron bell | `B.....b.S...b.t.` | crushing half-time + sparse glitches |
| depths | C locrian | 58 bpm | sub-heavy doom fuzz | iron plate | `B..b....S...B...` | doom march + sparse glitches |

Instead of Vessel singing bowls, the gritty harmony (`gpad_inst`) pairs a
growling Reese sub-bass with heavily driven saw/square chords and a churning
furnace drone, pumping harder under every beat in combat. The percussion kit
(`ikit_inst`) replaces the hand drum with an overdriven sub-kick, crunch
snare, iron-anvil clang and tight metallic rim ticks, and the shaker switches
to a ring-modulated metallic hi-hat. Its motifs are generated with syncopated
off-beats, pedal riffs, and angular intervals, and subtle 1-bar bender
glitches occasionally creep into fights, the abyss and the depths. It runs at
about 1.3–1.4% of one core.

Chords change every 2 or 4 bars, sometimes with the 7th added. They come from
a **progression that grows variations of itself** (the idea of a fractal
sequencer such as Bloom, written afresh):

- Each mood starts from a trunk of 4 chords, opening on the home chord, drawn
  from the mood's short list of chords.
- Below it grows a tree of variations, two under each, each made from the one
  above by one change: backwards, moved up the scale, mirrored, a chord or two
  nudged by a step, third or fourth, or reordered. Any chord the mood doesn't
  use moves to the nearest one it does, and no chord follows itself.
- Each time round the next variation down a path plays, and after the last
  level it returns to the trunk, sometimes on a new path. Now and then one
  trunk chord drifts and the tree regrows from it with the same changes.
- Levels below the trunk, and the chances (per return to the trunk) of a new
  path and of a drift:

| Mood | Levels | New path | Drift |
|---|---|---|---|
| shallow | 3 | 40% | 40% |
| deep | 2 | 35% | 30% |
| abyss | 2 | 30% | 20% |
| depths | 1 | 30% | 15% |

  So the surface wanders the most and the depths circle one progression. A new
  mood starts a new progression.

The chords play on a dark, gritty pad: each note is
two detuned band-limited saws, driven into a soft saturation, through a
resonant lowpass that breathes on a slow LFO. Some chords are **strummed**
(45% near the surface, down to 30% in the depths): the notes roll in up or
down, 180–350 ms apart, each quick to speak. The rest swell in, but every
note on a swell of its own length, so they never move as one block.

Under the chords a **pedal drone** holds the mood's root and its fifth, low,
through every chord change: the same saws with more drive and resonance,
under a filter that sweeps on its own over about 45 seconds. A sine bass
follows each chord's root. The pad, drone and bass cost about 0.85% of one
core.

The melody is built from **motifs**: short figures, each a rhythm and a
contour. Each depth gets three, made up when the game starts, so a depth
keeps its own themes for the whole game. They also drift: after a group of
phrases, one note of a motif sometimes moves by a step or by an eighth.
Phrases follow small **forms** such as `A a B a`, `A a a I` or `F A a I`:

- capital letters play a motif as written;
- small letters play a **variation** of it, made of one or two of: inverted,
  backwards, at half speed, thinned out, passing notes filled in, moved up a
  chord tone, a soft echo an octave up, or ending on a different chord tone;
- `F` is a free phrase that wanders the scale;
- `I` is an interlude, where the melody rests and the chord is softly
  arpeggiated.

Each phrase starts on a tone of the chord playing at the time, and accents
lean into the harmony. Rests between phrases are longer deeper down. A new
depth opens with an interlude. A mood change waits for the next bar line, and
depth 0 (death) fades the music out. Everything goes through its own
Freeverb-style reverb from `dsp.c` (4 combs and 2 allpasses per side).

### Fight music

In a fight the music steps up, in the same mood and key:

- **Drums:** each mood has a busier fight bar (slaps on the backbeat, more
  tones), played about 3 dB louder, with ghost strokes 80% of the time
  instead of 50%, more flams, and a fill before nearly every chord change.
- **Shaker:** seeds in a gourd on sixteenths (band-passed noise around
  6.5 kHz, swelling in over a few ms), accented on the off-beats, swung like
  the drum, off to the right. Busiest near the surface, sparse in the depths.
- **Pads:** more drive, a brighter and more resonant filter, a little louder,
  and they duck under every beat and swell back (a pump), bass included.
- **Chords** change twice as often (every bar near the surface).

| Mood | Fight drum bar | Fill | Shaker |
|---|---|---|---|
| shallow | `B.tTSgTtB.tTS.TS` | `TSTS` | `xxXxxxXxxxXxxxXx` |
| deep | `B.gtS.TgB.gtS.TT` | `tTSS` | `x.Xxx.Xxx.Xxx.Xx` |
| abyss | `B..tS.T.Bb.tS.Tt` | `tTTS` | `x.X.x.X.x.X.x.X.` |
| depths | `Bb..S.t.Bb.tS.T.` | `ttTS` | `..X.x.X...X.x.X.` |

**When.** Any combat sound starts it: a blow, a miss, a throw or a shot, by
the player or a monster. The game calls `snd_threat(monsters in sight)` once
a turn (`THREAT()` after the daemons in `command()`, counting with
`monsters_in_sight()` in `chase.c`, which leaves out a mimic still in
disguise). The fight holds while a monster is in sight, and ends once none
is and there has been no blow for 3 turns.

**Transitions.** It comes in on the next beat (about 0.3 s at most near the
surface), marked by a bass stroke and a slap, and the shaker and the pad's
heat rise over about 1.2 s. It leaves on a bar line, after two bars at
least, so one blow can't flicker it; the shaker and the pad cool over about
8 s.

Measured offline over 40 s each, it is 1.5 to 2 dB louder than the calm music
(peaks under 23k of 32k), and costs about 0.9% more of a core.

### Title music

The startup screen (Classic / Campaign) has a fifth mood of its own,
`MUSIC_TITLE`, started by `snd_title_music()` right after the sound starts.
It is A aeolian at 64 bpm and nearly all percussion: a soft hand-drum bar
(`b.....t.....g.t.`), a shaker that keeps going at 70% of its level without
a fight, a marimba phrase of two or three notes now and then, and a
felt-struck bowl as each chord goes by. It has no pads, bass or singing bowl.
The first level's `snd_ambience` takes over at the next bar line. Its peaks
sit about 6 dB under the shallow music, and it costs about 0.9% of a core.

### Glitches (the bender)

The music's finished output, reverb and all, goes through `bender.c`. That's
a beat-clocked buffer in the spirit of a data-bending glitch module, written
from scratch here. On each beat (or every second one) it takes the beat just
played and plays it back in slices:

- **repeats:** the capture is cut into 2^n slices and the reader loops the
  one it's on (a stutter on the grid);
- **bend:** an odd playback rate for the capture: an octave or a fifth up or
  down, backwards, or a tape-stop glide;
- **break:** extra slicing, jumps to random slices, and on the heavy side
  only the front of each slice heard;
- **freeze:** the buffer stops taking the music and keeps chewing what it has.

The wet signal then goes through a corruption: **decimate** (fewer bits,
held samples), **destroy** (exponential fuzz, levelled to the music) or
**filter** (a sweeping DJ low or high pass). During a glitch the corruption
is rerolled on 55% of beats: another effect, a new strength, or (a quarter
of the time) none, leaving the bare stutter. Slice ends fade over 2 ms,
and the mix glides in and out over 30 ms.

`music_glitch(intensity, bars)` rolls all of that at random for a bar or
two, from a light stutter at 0 to the lot at 1. The game can call it as
`snd_music_glitch(intensity, bars)`. The title mood rolls one on its own at
20% per bar, so measured offline about 8 glitches and 35 s of glitching in
2 minutes. A mood change ends a glitch. Measured offline, the corruptions at
full tilt run from -17 dB (high pass) to level with the clean music, with no
NaNs, and the whole title costs about 1% of a core.

### Singing bowls

The bowls are the author's **Vessel** physical model (`vessel/`, from the
Leviathan Rack plugin), reached through `vessel_bridge.h`. They play in every
mood:

- **A singing bowl** is rubbed around its rim and sings each chord's root. It
  is a dual bowl: two bowls 2.2 Hz apart, beating slowly. On a chord change
  the old one lifts off and rings down while another starts (3 of them).
- **A struck bowl** rings each chord change in, an octave over the bass. More
  mark the odd bar on the root, third or fifth (35% of bars near the surface,
  down to 25–35% deeper).
- In the abyss and the depths **the melody itself** is struck bowls.

A soft mallet barely excites a high bowl: felt loses about 40 dB from 110 Hz
to 1.3 kHz, while wood stays nearly even. So each struck note is evened out
from a table measured through the bridge (bowl, mallet, pitch), with at most
4× boost, so a soft mallet on a high note stays soft.

The bowls are the costly part of the music: about 6.5% of one core on
average, measured over 4 minutes of all four moods (Release, Balanced quality,
88.2 kHz inside). A singing dual bowl is about 4.3% while it sings, and a
struck tail about 0.3%. A bowl that has rung out sleeps and costs nothing.
Without them the music costs about 1%; with them, about 7%.

## In-game settings

The options screen (`O`) has four sliders at the bottom: **Master volume**
(scales everything), **Effects volume** (game event sounds), **Ambience
volume** and **Music volume**, then **Music depth**: `Auto` (follow the
dungeon) or `Shallow`, `Deep`, `Abyss` or `Depths` held on every level, and
**Music style**: `Original` or `Gritty`.
Clicking either, or Enter, steps to the next one. It is heard from the next bar.
On the Windows screen the options are a menu.
Click an option to change it. A slider follows a click or a drag on its bar,
or the mouse wheel over it; sliders take no keys. "Save file" opens the Save
As dialog. Changes are heard immediately. They're saved to `rogue-sound.ini`
in `Documents\Rogue` and loaded at startup.
`ROGUEOPTS=volume=60,effects=90,ambience=40,music=30,musicdepth=deep,musicstyle=gritty` also
works and wins over the file.

## Integration (done)

The Windows build now uses this. Game code calls `SOUND(SND_xxx)` and
`AMBIENCE(level)`, macros in `rogue.h` that compile to nothing unless
`ROGUE_SOUND` is defined (only the Windows CMake build defines it, so the Unix
build is unchanged). A post-build step copies `assets/kenney` and generates
the placeholders into `build/Release/sounds/`. Players can drop their own
WAVs into `sounds/custom/` to override any sound, or set `ROGUE_SOUND_DIR`
to a `;`-separated folder list.

The notes below record where everything went:

1. **CMakeLists.txt:** add `sound/sound.c sound/mixer.c sound/dsp.c
   sound/music.c sound/modal.c sound/sound_win32.c`, plus
   `sound/vessel_bridge.cpp` and `sound/vessel/*.cpp` (C++17, so the
   project enables CXX), to the `rogue` target,
   add `sound` to the include dirs, and link `winmm`.
   (Unix: the same files, with `sound/sound_null.c` instead of
   `sound/sound_win32.c`, in the Makefile.)
2. **Startup/shutdown.** `snd_init_default()` loads each event from the first
   matching pack in this order: custom, modeled, Kenney, placeholder.
   The modeled pack contains three takes each for bow release, player hit,
   critical hit, incoming hit, and gold. Call `snd_shutdown()` on exit.
3. **Hooks.** Each is one line, wrapped in `#ifdef ROGUE_WIN_SCREEN` like the
   existing `rogue_show_combat()` calls in `fight.c`. Function names are given
   rather than line numbers, since the code is moving:

| Event | Where |
|---|---|
| player hit / crit / monster hit | `hit()` in `fight.c`: `er == NULL` means the player is the attacker; the same `i % 4 == 0` test already picks `COMBAT_EXCELLENT` |
| player miss / monster miss | `miss()` in `fight.c` (same `er` test) |
| monster die | `killed()` in `fight.c` |
| throw | `missile()` in `weapons.c` |
| pickup / gold | `add_pack()` in `pack.c` (skip when `silent`), `money()` in `pack.c` |
| drop | `drop()` in `things.c` |
| equip / unequip | `wear()`/`wield()` (`armor.c`/`weapons.c`), `ring_on()` (`rings.c`); `take_off()`, `ring_off()` |
| quaff / read / zap / eat | `quaff()` `potions.c`, `read_scroll()` `scrolls.c`, `do_zap()` `sticks.c`, `eat()` `misc.c` |
| stairs + ambience | `new_level()` in `new_level.c`: `snd_play(SND_STAIRS); snd_ambience(level);` |
| door | `door_open()` in `move.c` |
| secret | `search()` in `command.c`, where a hidden door/trap is revealed |
| trap | `be_trapped()` in `move.c` |
| teleport | `teleport()` in `wizard.c` |
| level up | `check_level()` in `misc.c` (when the level actually rises) |
| death / win | `death()` / `total_winner()` in `rip.c`, preceded by `snd_ambience(0)` |

4. **Options:** a sound on/off and volume entry in `options.c`, saved with
   the other options.
5. Note that `to_death` fights (`F` command) skip `hit()`/`miss()` messages
   early, so they'd be silent unless the hook goes above that early return.
   That may be the better behaviour anyway.

## Assets in use

`sound/assets/kenney/` holds 57 WAVs converted from two CC0 packs by Kenney
([RPG Audio](https://kenney.nl/assets/rpg-audio) and
[Impact Sounds](https://kenney.nl/assets/impact-sounds)). Their license files
are copied alongside. Credit is optional under CC0, but it would be nice in
the game's credits: "Sound effects by Kenney (www.kenney.nl)".

Load it ahead of the placeholders:

```powershell
sound\build\Release\snd_demo.exe "sound/assets/kenney;sound/assets/placeholder" all
```

| Covered by Kenney (16 events + 2 ambience) | Still placeholder (8 events + the rest of ambience) |
|---|---|
| hits, crits, misses, monster hits/misses/deaths, throw, pickup, gold, drop, equip, unequip, read, stairs (3 footsteps stitched together), door, trap, `amb_creak`, `amb_stone` (distant pickaxe) | `quaff`, `zap`, `eat`, `secret`, `teleport`, `level_up`, `death`, `win` (all but `eat` physically modelled), all four ambience beds, `amb_drip`, `amb_gust`, `amb_rumble`, `amb_eerie` |

To regenerate the folder or change which file maps to which event, edit the
`$map` table in `tools/import_kenney.ps1` and rerun it. It needs the two zips
from kenney.nl ("Download", then "Continue without donating") and ffmpeg:

```powershell
.\sound\tools\import_kenney.ps1 -RpgZip ~\Downloads\kenney_rpg-audio.zip -ImpactZip ~\Downloads\kenney_impact-sounds.zip
```

## Candidate assets for the gaps

All of these are listed as **CC0** (public domain, no attribution required)
unless noted. Most ship **OGG**, which needs converting to WAV the same way
`import_kenney.ps1` does it, or the loader would need an OGG decoder such as
`stb_vorbis` (public domain).

**Effects**

| Pack | License | Good for |
|---|---|---|
| [80 CC0 RPG SFX](https://opengameart.org/content/80-cc0-rpg-sfx) (rubberduck) | CC0 per title (page not readable by me) | coins/gems (`gold`), item sounds (`pickup`), spells (`zap`, `teleport`) |
| [100 CC0 metal and wood SFX](https://opengameart.org/content/100-cc0-metal-and-wood-sfx) (rubberduck) | CC0 | doors, locks, `equip`, `trap` |
| [80 CC0 creature SFX](https://opengameart.org/content/80-cc0-creature-sfx) (rubberduck) | CC0 per title | monster grunts on `monster_hit`/`monster_die` |
| [RPG Sound Pack](https://opengameart.org/content/rpg-sound-pack) (95 WAVs) | CC0 (per search listing) | battle, spells, drink (`quaff`), throw |
| [512 sound effects (8-bit style)](https://opengameart.org/content/512-sound-effects-8-bit-style) (SubspaceAudio) | CC0 (per search listing) | a full retro set, if a chiptune feel is wanted |
| [Kenney: Interface Sounds](https://kenney.nl/assets/interface-sounds) | CC0 | menus/options only |

**Ambience**

| Asset | License | Good for |
|---|---|---|
| [Dark Cavern Ambient](https://opengameart.org/content/dark-cavern-ambient) | CC0 (per search listing) | `amb_bed_abyss` / `amb_bed_depths` (file 002 is a continuous loop) |
| [Loopable Dungeon Ambience](https://opengameart.org/content/loopable-dungeon-ambience) | **license unverified** | `amb_bed_shallow`/`deep` (low wind + drips) |
| [Good CC0 ambient (collection)](https://opengameart.org/content/good-cc0-ambient) | CC0 collection | browsing for more beds |
| [Dripping Water](https://opengameart.org/comment/40366) | **CC-BY 3.0: needs credit** | `amb_drip` |

Pages marked "per search listing" or "unverified" returned HTTP 403 to automated
fetching. Check the license on each page before using it, and keep a
`sounds/CREDITS.txt` listing every file's source and license either way.
