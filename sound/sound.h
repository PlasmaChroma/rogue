/*
 * sound.h -- event-driven sound effects for Rogue.
 *
 * See sound/README.md.
 *
 * The game only ever calls snd_play(SND_xxx).  Which file plays, how
 * overlapping sounds are mixed, and whether audio exists at all on this
 * platform are all hidden behind this interface.  Every function is a
 * safe no-op if snd_init() failed or was never called.
 */
#ifndef ROGUE_SOUND_H
#define ROGUE_SOUND_H

typedef enum {
    /* combat */
    SND_PLAYER_HIT,         /* you hit a monster */
    SND_PLAYER_CRIT,        /* you hit a monster hard ("excellent" hit) */
    SND_PLAYER_MISS,        /* you swing and miss */
    SND_MONSTER_HIT,        /* a monster hits you */
    SND_MONSTER_MISS,       /* a monster misses you */
    SND_MONSTER_DIE,        /* you killed something */
    SND_THROW,              /* you throw something by hand (dagger, dart) */
    SND_SHOOT,              /* you fire an arrow from a bow */
    SND_MISSILE_HIT,        /* a thrown or fired missile strikes a monster */
    SND_ARROW_HIT,          /* an arrow strikes a monster */
    SND_MISSILE_MISS,       /* it misses, or lands against a wall */
    /* items */
    SND_PICKUP,             /* item added to your pack */
    SND_GOLD,               /* gold picked up */
    SND_DROP,               /* item dropped */
    SND_EQUIP,              /* wear armor, wield weapon, put on ring */
    SND_UNEQUIP,            /* take off armor / ring */
    SND_QUAFF,              /* drink a potion */
    SND_READ,               /* read a scroll */
    SND_ZAP,                /* zap a wand or staff */
    SND_EAT,                /* eat food */
    /* world */
    SND_STAIRS,             /* move to a new level */
    SND_DOOR,               /* step into a room through a door */
    SND_SECRET,             /* search revealed a secret door or trap */
    SND_TRAP,               /* you sprang a trap */
    SND_TELEPORT,           /* you were teleported */
    SND_LEVEL_UP,           /* experience level gained */
    SND_DEATH,              /* you died */
    SND_WIN,                /* you escaped with the amulet */
    SND_COUNT
} snd_event;

/*
 * snd_init: open the audio device and load every <name>.wav and
 * <name>_1.wav .. <name>_8.wav found in `dir` (event names are listed in
 * snd_event_name()).  `dir` may be a ';'-separated search list of up to
 * 4 folders, e.g. "sounds/custom;sounds/kenney;sounds/placeholder": for
 * each sound the first folder that has it wins, so later folders fill
 * gaps.  Missing files simply mean that event is silent.
 * Returns 1 if audio is running, 0 if it is unavailable (still safe).
 */
int         snd_init(const char *dir);
/*
 * snd_init_default: snd_init with the game's standard search list, all
 * beside the executable: sounds/custom (player overrides), sounds/kenney,
 * sounds/placeholder.  ROGUE_SOUND_DIR, if set, replaces the list.
 */
int         snd_init_default(void);
void        snd_shutdown(void);
/*
 * Offline: load like snd_init but open no device; snd_render then mixes
 * the next `frames` stereo frames into out, and time (rate limits,
 * combat staggering) follows the frames rendered.  For tests and tools.
 */
int         snd_init_offline(const char *dir);
void        snd_render(short *out, int frames);

void        snd_play(snd_event ev);

/*
 * A live, physically modelled strike on the effects bus, made at the
 * moment it is called rather than read from a file, so every hit can be
 * tuned to what was hit: the body (wood, skin, metal...), its pitch, how
 * long it rings, how hard the striker was (Hz: ~300 felt .. ~8000
 * steel), loudness 0..1 and pan -100..100.  See modal.h for the bodies.
 */
typedef enum {
    SND_BODY_STRING, SND_BODY_BAR, SND_BODY_MARIMBA, SND_BODY_DRUM,
    SND_BODY_PLATE, SND_BODY_BELL, SND_BODY_GLASS, SND_BODIES
} snd_body;
void        snd_strike(snd_body body, float freq_hz, float decay_s,
                       float hardness_hz, float amp, int pan);
/*
 * Layer a strike on the next hit sound (player_hit, player_crit,
 * monster_hit, missile_hit, arrow_hit): it starts with that sound, takes
 * the same place in the combat stagger, and is dropped with it.  A
 * critical hit strikes harder.  An armed strike that no hit claims
 * within a quarter of a second, or that another sound comes before,
 * is discarded.  Combat code calls this once it knows a blow landed.
 */
void        snd_arm_strike(snd_body body, float freq_hz, float decay_s,
                           float hardness_hz, float amp);

/* master volume, 0..100 (default 80); 0 or enabled==0 mutes */
void        snd_set_volume(int volume);
int         snd_get_volume(void);
/* game event sounds only (not ambience or music), on top of master */
void        snd_set_effects_volume(int volume);     /* 0..100, default 100 */
int         snd_get_effects_volume(void);
void        snd_set_enabled(int enabled);
int         snd_get_enabled(void);

/*
 * Ambience: a looping bed plus occasional random one-shots (drips, gusts,
 * rumbles...) that runs on the audio thread, so it keeps going while the
 * game waits for a key.  Call snd_ambience(depth) on every level change;
 * the dungeon depth picks a tier (shallow 1-6, deep 7-13, abyss 14-20,
 * depths 21+) and changing tier crossfades.  depth 0 fades ambience out
 * (death screen, menus).  Files: amb_bed_<tier>.wav and amb_<kind>[_N].wav,
 * see sound/README.md.
 */
void        snd_ambience(int depth);
/* the zone a dungeon level is in, as the ambience and music hear it:
   "Shallow" (1-6), "Deep" (7-13), "Abyss" (14-20), "Depths" (21+);
   NULL at depth 0 */
const char *snd_zone_name(int depth);
void        snd_set_ambience_volume(int volume);    /* 0..100, default 60 */

/*
 * Where the player is standing, for the room reverb that colours every
 * game sound: a room of width x height map cells (walls included), or a
 * corridor or maze passage (size ignored).  Call it whenever the space
 * changes; the reverb glides to the new size over about a second.  The
 * depth (snd_ambience) sets the ceiling and how hard and wet the stone
 * is, so the same room rings longer further down.
 */
typedef enum { SND_SPACE_ROOM, SND_SPACE_CORRIDOR, SND_SPACE_MAZE } snd_space;
void        snd_room(snd_space kind, int width, int height);
int         snd_get_ambience_volume(void);

/*
 * Procedural music (music.c) follows snd_ambience's depth: one mood per
 * ambience tier, silent at depth 0.  Master volume applies on top.
 */
void        snd_set_music_volume(int volume);       /* 0..100, default 40 */
int         snd_get_music_volume(void);
/*
 * Which mood the music plays: SND_DEPTH_AUTO follows the dungeon depth,
 * the others hold one mood on every level (still silent at depth 0).
 * A change is heard from the next bar.
 */
enum { SND_DEPTH_AUTO, SND_DEPTH_SHALLOW, SND_DEPTH_DEEP, SND_DEPTH_ABYSS,
       SND_DEPTH_DEPTHS, SND_DEPTHS };
void        snd_set_music_depth(int depth);         /* SND_DEPTH_xxx */
int         snd_get_music_depth(void);
/* "auto", "shallow", "deep", "abyss", "depths"; NULL if out of range */
const char *snd_music_depth_name(int depth);

/*
 * Which soundtrack plays: SND_STYLE_ORIGINAL (acoustic/bowls/hand drum)
 * or SND_STYLE_GRITTY (industrial synth/Reese bass/iron percussion).
 * A change is heard from the next bar.
 */
enum { SND_STYLE_ORIGINAL, SND_STYLE_GRITTY, SND_STYLES };
void        snd_set_music_style(int style);         /* SND_STYLE_xxx */
int         snd_get_music_style(void);
/* "original", "gritty"; NULL if out of range */
const char *snd_music_style_name(int style);

/*
 * Fight music.  Any combat sound (a blow, a miss, a throw) starts it, and
 * it keeps going while the player can see a monster.  Call
 * snd_threat(monsters in sight) once a turn: with none in sight and no
 * blow for a few turns the music steps back down.
 */
void        snd_threat(int monsters_in_sight);

/*
 * Title music: light percussion for the screen before a game starts.
 * The first snd_ambience(depth) takes over from it.
 */
void        snd_title_music(void);

/*
 * A glitch in the music: for `bars` bars it stutters, bends and corrupts
 * (intensity 0..1, from a light stutter to the lot), then comes back.
 */
void        snd_music_glitch(float intensity, int bars);

/*
 * Volume settings as a tiny text file ("volume=80", "ambience=60",
 * "music=40", "musicdepth=auto").
 * Load is fine before snd_init; a missing file keeps the defaults.
 * Both return 1 on success.
 */
int         snd_load_settings(const char *path);
int         snd_save_settings(const char *path);

/* file-name stem for an event, e.g. "player_hit"; NULL if out of range */
const char *snd_event_name(snd_event ev);
/* how many variants were loaded for an event (0 = silent) */
int         snd_variant_count(snd_event ev);

#endif
