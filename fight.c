/*
 * All the fighting gets done here
 *
 * @(#)fight.c	4.67 (Berkeley) 09/06/83
 *
 * Rogue: Exploring the Dungeons of Doom
 * Copyright (C) 1980-1983, 1985, 1999 Michael Toy, Ken Arnold and Glenn Wichman
 * All rights reserved.
 *
 * See the file LICENSE.TXT for full copyright and licensing information.
 */

#include <stdlib.h>
#include <curses.h>
#include <string.h>
#include <ctype.h>
#ifdef ROGUE_WIN_SCREEN
#include "console.h"
#endif
#include "rogue.h"

#define	EQSTR(a, b)	(strcmp(a, b) == 0)

char *h_names[] = {		/* strings for hitting */
	" scored an excellent hit on ",
	" hit ",
	" have injured ",
	" swing and hit ",
	" scored an excellent hit on ",
	" hit ",
	" has injured ",
	" swings and hits "
};

char *m_names[] = {		/* strings for missing */
	" miss",
	" swing and miss",
	" barely miss",
	" don't hit",
	" misses",
	" swings and misses",
	" barely misses",
	" doesn't hit",
};

/*
 * adjustments to hit probabilities due to strength
 */
static int str_plus[] = {
    -7, -6, -5, -4, -3, -2, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1,
    1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3,
};

/*
 * adjustments to damage done due to strength
 */
static int add_dam[] = {
    -7, -6, -5, -4, -3, -2, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 3,
    3, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 6
};

#ifdef ROGUE_SOUND
/*
 * Live strikes: a landed blow also rings what was hit, struck by what
 * hit it (snd_arm_strike, layered under the recorded hit sound).  What
 * was hit sets the body and its pitch -- a monster's hide, scales, wood
 * or wraith-stuff and its size, or the hero's armour -- and what hit it
 * sets how hard the strike is and how loud.
 */
enum { HIDE, SCALES, WOOD, PLANT, GHOST, ICE };

static const struct { char stuff, size; } mon_stuff[26] = {	/* 'A'..'Z' */
    { HIDE, 5 },   { HIDE, 1 },   { HIDE, 7 },   { SCALES, 9 },	/* A B C D */
    { HIDE, 4 },   { PLANT, 5 },  { HIDE, 8 },   { HIDE, 4 },	/* E F G H */
    { ICE, 5 },    { SCALES, 9 }, { HIDE, 1 },   { HIDE, 2 },	/* I J K L */
    { SCALES, 5 }, { HIDE, 3 },   { HIDE, 5 },   { GHOST, 5 },	/* M N O P */
    { HIDE, 6 },   { SCALES, 2 }, { SCALES, 2 }, { HIDE, 8 },	/* Q R S T */
    { HIDE, 7 },   { HIDE, 5 },   { GHOST, 5 },  { WOOD, 5 },	/* U V W X */
    { HIDE, 8 },   { HIDE, 5 },					/* Y Z */
};

static int
mon_index(THING *tp)
{
    return tp->t_type >= 'A' && tp->t_type <= 'Z' ? tp->t_type - 'A' : 'O' - 'A';
}

/* the hero lands a blow on tp with weap (NULL or not a weapon: bare hands) */
static void
arm_hero_strike(THING *weap, THING *tp)
{
    static const struct { float hard, amp; } weap_strike[MAXWEAPONS] = {
	{ 1800, 0.90f },	/* mace: a heavy, blunt head */
	{ 5500, 0.75f },	/* long sword */
	{ 1200, 0.50f },	/* bow, swung */
	{ 6000, 0.50f },	/* arrow */
	{ 7000, 0.55f },	/* dagger */
	{ 4500, 0.95f },	/* two-handed sword */
	{ 6500, 0.35f },	/* dart */
	{ 7500, 0.40f },	/* shuriken */
	{ 4000, 0.70f },	/* spear */
    };
    float hard = 350, amp = 0.5f, size, freq, decay;
    snd_body body;
    int m = mon_index(tp);

    if (weap != NULL && weap->o_type == WEAPON && weap->o_which < MAXWEAPONS)
    {
	hard = weap_strike[weap->o_which].hard;
	amp = weap_strike[weap->o_which].amp;
    }
    else if (weap != NULL)		/* some other thrown thing */
	hard = 1500, amp = 0.4f;
    size = mon_stuff[m].size;
    switch (mon_stuff[m].stuff)
    {
    case SCALES:
	body = SND_BODY_PLATE;
	freq = 700.0f / (1 + size * 0.25f);
	decay = 0.25f;
	break;
    case WOOD:			/* the xeroc's chest-and-lid disguise */
	body = SND_BODY_BAR;
	freq = 300;
	decay = 0.35f;
	break;
    case PLANT:
	body = SND_BODY_MARIMBA;
	freq = 180;
	decay = 0.3f;
	break;
    case GHOST:
	body = SND_BODY_GLASS;
	freq = 900;
	decay = 0.9f;
	break;
    case ICE:
	body = SND_BODY_GLASS;
	freq = 1400;
	decay = 0.6f;
	break;
    default:			/* hide: a drum, deeper for bigger beasts */
	body = SND_BODY_DRUM;
	freq = 240.0f / (1 + size * 0.35f);
	if (freq < 60)
	    freq = 60;
	decay = 0.12f + size * 0.02f;
	break;
    }
    snd_arm_strike(body, freq, decay, hard, amp);
}

/* monster mp lands a blow on the hero: its weight against the armour */
static void
arm_monster_strike(THING *mp)
{
    static const struct { char body; float freq, decay; } arm_strike[MAXARMORS] = {
	{ SND_BODY_DRUM,  130, 0.12f },	/* leather */
	{ SND_BODY_PLATE, 1100, 0.30f },	/* ring mail: a jangle */
	{ SND_BODY_DRUM,  150, 0.15f },	/* studded leather */
	{ SND_BODY_PLATE, 750, 0.35f },	/* scale mail */
	{ SND_BODY_PLATE, 1300, 0.28f },	/* chain mail: bright, short */
	{ SND_BODY_BAR,   520, 0.40f },	/* splint mail */
	{ SND_BODY_PLATE, 520, 0.50f },	/* banded mail */
	{ SND_BODY_PLATE, 330, 0.80f },	/* plate mail: a deep ring */
    };
    int m = mon_index(mp), size = mon_stuff[m].size;
    float hard, amp = 0.35f + 0.06f * size;

    switch (mon_stuff[m].stuff)
    {
    case GHOST:			/* a chilling touch, not a blow */
    case ICE:
	hard = 2500;
	amp *= 0.6f;
	break;
    case SCALES:		/* claws and fangs */
	hard = 1200;
	break;
    default:			/* bigger beasts hit heavier, duller */
	hard = 1600.0f - 90.0f * size;
	break;
    }
    if (cur_armor != NULL && cur_armor->o_which < MAXARMORS)
	snd_arm_strike((snd_body)arm_strike[cur_armor->o_which].body,
		       arm_strike[cur_armor->o_which].freq,
		       arm_strike[cur_armor->o_which].decay, hard, amp);
    else				/* no armour: flesh */
	snd_arm_strike(SND_BODY_DRUM, 170, 0.15f, hard, amp);
}
#endif

/*
 * fight:
 *	The player attacks the monster.
 */
int
fight(coord *mp, THING *weap, bool thrown)
{
    register THING *tp;
    register bool did_hit = TRUE;
    register char *mname, ch;

    /*
     * Find the monster we want to fight
     */
#ifdef MASTER
    if ((tp = moat(mp->y, mp->x)) == NULL)
	debug("Fight what @ %d,%d", mp->y, mp->x);
#else
    tp = moat(mp->y, mp->x);
#endif
    /*
     * Since we are fighting, things are not quiet so no healing takes
     * place.
     */
    count = 0;
    quiet = 0;
    runto(mp);
    /*
     * Let him know it was really a xeroc (if it was one).
     */
    ch = '\0';
    if (tp->t_type == 'X' && tp->t_disguise != 'X' && !on(player, ISBLIND))
    {
	tp->t_disguise = 'X';
	if (on(player, ISHALU)) {
	    ch = (char)(rnd(26) + 'A');
	    mvaddch(tp->t_pos.y, tp->t_pos.x, ch);
	}
	msg(choose_str("heavy!  That's a nasty critter!",
		       "wait!  That's a xeroc!"));
	if (!thrown)
	    return FALSE;
    }
    mname = set_mname(tp);
    const coord *target = NULL;
#ifdef ROGUE_WIN_SCREEN
    if (see_monst(tp) || on(player, SEEMONST))
	target = &tp->t_pos;
    if (!thrown && target && weap)
        rogue_show_swing(mp->y - hero.y, mp->x - hero.x, weap->o_type, weap->o_which);
#endif
    did_hit = FALSE;
    has_hit = (terse && !to_death);
    if (roll_em(&player, tp, weap, thrown))
    {
	did_hit = FALSE;
#ifdef ROGUE_SOUND
	arm_hero_strike(weap, tp);
#endif
	if (thrown)
	{
	    thunk(weap, mname, terse);
#ifdef ROGUE_WIN_SCREEN
	    if (target)
		rogue_show_combat(target->y, target->x, hero.y, hero.x, COMBAT_HIT, FALSE);
#endif
	}
	else
	    hit((char *) NULL, mname, terse, target, &hero);
	if (on(player, CANHUH))
	{
	    did_hit = TRUE;
	    tp->t_flags |= ISHUH;
	    player.t_flags &= ~CANHUH;
	    endmsg();
	    has_hit = FALSE;
	    msg("your hands stop glowing %s", pick_color("red"));
	}
	if (tp->t_stats.s_hpt <= 0)
	    killed(tp, TRUE);
	else if (did_hit && !on(player, ISBLIND))
	    msg("%s appears confused", mname);
	did_hit = TRUE;
    }
    else
    {
#ifdef ROGUE_WIN_SCREEN
	if (target)
	    rogue_show_combat(target->y, target->x, hero.y, hero.x, COMBAT_MISS, FALSE);
#endif
	if (thrown)
	    bounce(weap, mname, terse);
	else
	    miss((char *) NULL, mname, terse);
    }
    return did_hit;
}

/*
 * attack:
 *	The monster attacks the player
 */
int
attack(THING *mp)
{
    register char *mname;
    register int oldhp;

    /*
     * Since this is an attack, stop running and any healing that was
     * going on at the time.
     */
    running = FALSE;
    count = 0;
    quiet = 0;
    if (to_death && !on(*mp, ISTARGET))
    {
	to_death = FALSE;
	kamikaze = FALSE;
    }
    if (mp->t_type == 'X' && mp->t_disguise != 'X' && !on(player, ISBLIND))
    {
	mp->t_disguise = 'X';
	if (on(player, ISHALU))
	    mvaddch(mp->t_pos.y, mp->t_pos.x, rnd(26) + 'A');
    }
    mname = set_mname(mp);
    const coord *source = (see_monst(mp) || on(player, SEEMONST)) ? &mp->t_pos : &hero;
    oldhp = pstats.s_hpt;
    if (roll_em(mp, &player, (THING *) NULL, FALSE))
    {
#ifdef ROGUE_SOUND
	arm_monster_strike(mp);
#endif
	if (mp->t_type != 'I')
	{
	    if (has_hit)
		addmsg(".  ");
	    hit(mname, (char *) NULL, FALSE, &hero, source);
	}
	else
	{
	    SOUND(SND_MONSTER_HIT);	/* ice monster: no hit() message */
#ifdef ROGUE_WIN_SCREEN
	    rogue_show_combat(hero.y, hero.x, source->y, source->x, COMBAT_HIT, TRUE);
#endif
	    if (has_hit)
		endmsg();
	}
	has_hit = FALSE;
	if (pstats.s_hpt <= 0)
	    death(mp->t_type);	/* Bye bye life ... */
	else if (!kamikaze)
	{
	    oldhp -= pstats.s_hpt;
	    if (oldhp > max_hit)
		max_hit = oldhp;
	    if (pstats.s_hpt <= max_hit)
		to_death = FALSE;
	}
	if (!on(*mp, ISCANC))
	    switch (mp->t_type)
	    {
		case 'A':
		    /*
		     * If an aquator hits, you can lose armor class.
		     */
		    rust_armor(cur_armor);
		when 'I':
		    /*
		     * The ice monster freezes you
		     */
		    player.t_flags &= ~ISRUN;
		    if (!no_command)
		    {
			addmsg("you are frozen");
			if (!terse)
			    addmsg(" by the %s", mname);
			endmsg();
		    }
		    no_command += rnd(2) + 2;
		    if (no_command > BORE_LEVEL)
			death('h');
		when 'R':
		    /*
		     * Rattlesnakes have poisonous bites
		     */
		    if (!save(VS_POISON))
		    {
			if (!ISWEARING(R_SUSTSTR))
			{
			    chg_str(-1);
			    if (!terse)
				msg("you feel a bite in your leg and now feel weaker");
			    else
				msg("a bite has weakened you");
			}
			else if (!to_death)
			{
			    if (!terse)
				msg("a bite momentarily weakens you");
			    else
				msg("bite has no effect");
			}
		    }
		when 'W':
		case 'V':
		    /*
		     * Wraiths might drain energy levels, and Vampires
		     * can steal max_hp
		     */
		    if (rnd(100) < (mp->t_type == 'W' ? 15 : 30))
		    {
			register int fewer;

			if (mp->t_type == 'W')
			{
			    if (pstats.s_exp == 0)
				death('W');		/* All levels gone */
			    if (--pstats.s_lvl == 0)
			    {
				pstats.s_exp = 0;
				pstats.s_lvl = 1;
			    }
			    else
				pstats.s_exp = e_levels[pstats.s_lvl-1]+1;
			    fewer = roll(1, 10);
			}
			else
			    fewer = roll(1, 3);
			pstats.s_hpt -= fewer;
			max_hp -= fewer;
			if (pstats.s_hpt <= 0)
			    pstats.s_hpt = 1;
			if (max_hp <= 0)
			    death(mp->t_type);
			msg("you suddenly feel weaker");
		    }
		when 'F':
		    /*
		     * Venus Flytrap stops the poor guy from moving
		     */
		    player.t_flags |= ISHELD;
		    sprintf(monsters['F'-'A'].m_stats.s_dmg,"%dx1", ++vf_hit);
		    if (--pstats.s_hpt <= 0)
			death('F');
		when 'L':
		{
		    /*
		     * Leperachaun steals some gold
		     */
		    register int lastpurse;

		    lastpurse = purse;
		    purse -= GOLDCALC;
		    if (!save(VS_MAGIC))
			purse -= GOLDCALC + GOLDCALC + GOLDCALC + GOLDCALC;
		    if (purse < 0)
			purse = 0;
		    remove_mon(&mp->t_pos, mp, FALSE);
                    mp=NULL;
		    if (purse != lastpurse)
			msg("your purse feels lighter");
		}
		when 'N':
		{
		    register THING *obj, *steal;
		    register int nobj;

		    /*
		     * Nymph's steal a magic item, look through the pack
		     * and pick out one we like.
		     */
		    steal = NULL;
		    for (nobj = 0, obj = pack; obj != NULL; obj = next(obj))
			if (obj != cur_armor && obj != cur_weapon
			    && obj != cur_ring[LEFT] && obj != cur_ring[RIGHT]
			    && is_magic(obj) && rnd(++nobj) == 0)
				steal = obj;
		    if (steal != NULL)
		    {
			remove_mon(&mp->t_pos, moat(mp->t_pos.y, mp->t_pos.x), FALSE);
                        mp=NULL;
			leave_pack(steal, FALSE, FALSE);
			msg("she stole %s!", inv_name(steal, TRUE));
			discard(steal);
		    }
		}
		otherwise:
		    break;
	    }
    }
    else if (mp->t_type != 'I')
    {
	if (has_hit)
	{
	    addmsg(".  ");
	    has_hit = FALSE;
	}
	if (mp->t_type == 'F')
	{
	    pstats.s_hpt -= vf_hit;
	    if (pstats.s_hpt <= 0)
		death(mp->t_type);	/* Bye bye life ... */
	}
#ifdef ROGUE_WIN_SCREEN
	rogue_show_combat(hero.y, hero.x, source->y, source->x, COMBAT_MISS, TRUE);
#endif
	miss(mname, (char *) NULL, FALSE);
    }
    if (fight_flush && !to_death)
	flush_type();
    count = 0;
    status();
    if (mp == NULL)
        return(-1);
    else
        return(0);
}

/*
 * set_mname:
 *	return the monster name for the given monster
 */
char *
set_mname(THING *tp)
{
    int ch;
    char *mname;
    static char tbuf[MAXSTR] = { 't', 'h', 'e', ' ' };

    if (!see_monst(tp) && !on(player, SEEMONST))
	return (terse ? "it" : "something");
    else if (on(player, ISHALU))
    {
	move(tp->t_pos.y, tp->t_pos.x);
	ch = toascii(inch());
	if (!isupper(ch))
	    ch = rnd(26);
	else
	    ch -= 'A';
	mname = monsters[ch].m_name;
    }
    else
	mname = monsters[tp->t_type - 'A'].m_name;
    strcpy(&tbuf[4], mname);
    return tbuf;
}

/*
 * swing:
 *	Returns true if the swing hits
 */
int
swing(int at_lvl, int op_arm, int wplus)
{
    int res = rnd(20);
    int need = (20 - at_lvl) - op_arm;

    return (res + wplus >= need);
}

/*
 * roll_em:
 *	Roll several attacks
 */
bool
roll_em(THING *thatt, THING *thdef, THING *weap, bool hurl)
{
    register struct stats *att, *def;
    register char *cp;
    register int ndice, nsides, def_arm;
    register bool did_hit = FALSE;
    register int hplus;
    register int dplus;
    register int damage;

    att = &thatt->t_stats;
    def = &thdef->t_stats;
    if (weap == NULL)
    {
	cp = att->s_dmg;
	dplus = 0;
	hplus = 0;
    }
    else
    {
	hplus = (weap == NULL ? 0 : weap->o_hplus);
	dplus = (weap == NULL ? 0 : weap->o_dplus);
	if (weap == cur_weapon)
	{
	    if (ISRING(LEFT, R_ADDDAM))
		dplus += cur_ring[LEFT]->o_arm;
	    else if (ISRING(LEFT, R_ADDHIT))
		hplus += cur_ring[LEFT]->o_arm;
	    if (ISRING(RIGHT, R_ADDDAM))
		dplus += cur_ring[RIGHT]->o_arm;
	    else if (ISRING(RIGHT, R_ADDHIT))
		hplus += cur_ring[RIGHT]->o_arm;
	}
	cp = weap->o_damage;
	if (hurl)
	{
	    if ((weap->o_flags&ISMISL) && cur_weapon != NULL &&
	      cur_weapon->o_which == weap->o_launch)
	    {
		cp = weap->o_hurldmg;
		hplus += cur_weapon->o_hplus;
		dplus += cur_weapon->o_dplus;
	    }
	    else if (weap->o_launch < 0)
		cp = weap->o_hurldmg;
	}
    }
    /*
     * If the creature being attacked is not running (alseep or held)
     * then the attacker gets a plus four bonus to hit.
     */
    if (!on(*thdef, ISRUN))
	hplus += 4;
    def_arm = def->s_arm;
    if (def == &pstats)
    {
	if (cur_armor != NULL)
	    def_arm = cur_armor->o_arm;
	if (ISRING(LEFT, R_PROTECT))
	    def_arm -= cur_ring[LEFT]->o_arm;
	if (ISRING(RIGHT, R_PROTECT))
	    def_arm -= cur_ring[RIGHT]->o_arm;
    }
    while(cp != NULL && *cp != '\0')
    {
	ndice = atoi(cp);
	if ((cp = strchr(cp, 'x')) == NULL)
	    break;
	nsides = atoi(++cp);
	if (swing(att->s_lvl, def_arm, hplus + str_plus[att->s_str]))
	{
	    int proll;

	    proll = roll(ndice, nsides);
#ifdef MASTER
	    if (ndice + nsides > 0 && proll <= 0)
		debug("Damage for %dx%d came out %d, dplus = %d, add_dam = %d, def_arm = %d", ndice, nsides, proll, dplus, add_dam[att->s_str], def_arm);
#endif
	    damage = dplus + proll + add_dam[att->s_str];
	    def->s_hpt -= max(0, damage);
	    did_hit = TRUE;
	}
	if ((cp = strchr(cp, '/')) == NULL)
	    break;
	cp++;
    }
    return did_hit;
}

/*
 * prname:
 *	The print name of a combatant
 */
char *
prname(char *mname, bool upper)
{
    static char tbuf[MAXSTR];

    *tbuf = '\0';
    if (mname == 0)
	strcpy(tbuf, "you"); 
    else
	strcpy(tbuf, mname);
    if (upper)
	*tbuf = (char) toupper(*tbuf);
    return tbuf;
}

/*
 * thunk:
 *	A missile hits a monster
 */
void
thunk(THING *weap, char *mname, bool noend)
{
    SOUND(weap->o_type == WEAPON && weap->o_which == ARROW ?
          SND_ARROW_HIT : SND_MISSILE_HIT);
    if (to_death)
	return;
    if (weap->o_type == WEAPON)
	addmsg("the %s hits ", weap_info[weap->o_which].oi_name);
    else
	addmsg("you hit ");
    addmsg("%s", mname);
    if (!noend)
	endmsg();
}

/*
 * hit:
 *	Print a message to indicate a succesful hit
 */

void
hit(char *er, char *ee, bool noend, const coord *target, const coord *source)
{
    int i = 1;
    char *s;
    extern char *h_names[];

    if (to_death)
    {
	SOUND(er == NULL ? SND_PLAYER_HIT : SND_MONSTER_HIT);
#ifdef ROGUE_WIN_SCREEN
	if (target)
	    rogue_show_combat(target->y, target->x, source->y, source->x, COMBAT_HIT, er != NULL);
#endif
	return;
    }
    addmsg(prname(er, TRUE));
    if (terse)
	s = " hit";
    else
    {
	i = rnd(4);
	if (er != NULL)
	    i += 4;
	s = h_names[i];
    }
    SOUND(er != NULL ? SND_MONSTER_HIT :
	  i % 4 == 0 ? SND_PLAYER_CRIT : SND_PLAYER_HIT);
#ifdef ROGUE_WIN_SCREEN
    if (target)
	rogue_show_combat(target->y, target->x, source->y, source->x,
	                  i % 4 == 0 ? COMBAT_EXCELLENT : COMBAT_HIT, er != NULL);
#else
    (void)target;
    (void)source;
#endif
    addmsg(s);
    if (!terse)
	addmsg(prname(ee, FALSE));
    if (!noend)
	endmsg();
}

/*
 * miss:
 *	Print a message to indicate a poor swing
 */
void
miss(char *er, char *ee, bool noend)
{
    int i;
    extern char *m_names[];

    SOUND(er == NULL ? SND_PLAYER_MISS : SND_MONSTER_MISS);
    if (to_death)
	return;
    addmsg(prname(er, TRUE));
    if (terse)
	i = 0;
    else
	i = rnd(4);
    if (er != NULL)
	i += 4;
    addmsg(m_names[i]);
    if (!terse)
	addmsg(" %s", prname(ee, FALSE));
    if (!noend)
	endmsg();
}

/*
 * bounce:
 *	A missile misses a monster
 */
void
bounce(THING *weap, char *mname, bool noend)
{
    SOUND(SND_MISSILE_MISS);
    if (to_death)
	return;
    if (weap->o_type == WEAPON)
	addmsg("the %s misses ", weap_info[weap->o_which].oi_name);
    else
	addmsg("you missed ");
    addmsg(mname);
    if (!noend)
	endmsg();
}

/*
 * remove_mon:
 *	Remove a monster from the screen
 */
void
remove_mon(coord *mp, THING *tp, bool waskill)
{
    register THING *obj, *nexti;

    for (obj = tp->t_pack; obj != NULL; obj = nexti)
    {
	nexti = next(obj);
	obj->o_pos = tp->t_pos;
	detach(tp->t_pack, obj);
	if (waskill)
	    fall(obj, FALSE);
	else
	    discard(obj);
    }
    moat(mp->y, mp->x) = NULL;
    mvaddch(mp->y, mp->x, tp->t_oldch);
    detach(mlist, tp);
    if (on(*tp, ISTARGET))
    {
	kamikaze = FALSE;
	to_death = FALSE;
	if (fight_flush)
	    flush_type();
    }
    discard(tp);
}

/*
 * killed:
 *	Called to put a monster to death
 */
void
killed(THING *tp, bool pr)
{
    char *mname;

    SOUND(SND_MONSTER_DIE);
    pstats.s_exp += tp->t_stats.s_exp;

    /*
     * If the monster was a venus flytrap, un-hold him
     */
    switch (tp->t_type)
    {
	case 'F':
	    player.t_flags &= ~ISHELD;
	    vf_hit = 0;
	    strcpy(monsters['F'-'A'].m_stats.s_dmg, "000x0");
	when 'L':
	{
	    THING *gold;

	    if (fallpos(&tp->t_pos, &tp->t_room->r_gold) && level >= max_level)
	    {
		gold = new_item();
		gold->o_type = GOLD;
		gold->o_goldval = GOLDCALC;
		if (save(VS_MAGIC))
		    gold->o_goldval += GOLDCALC + GOLDCALC
				     + GOLDCALC + GOLDCALC;
		attach(tp->t_pack, gold);
	    }
	}
    }
    /*
     * Get rid of the monster.
     */
    mname = set_mname(tp);
    remove_mon(&tp->t_pos, tp, TRUE);
    if (pr)
    {
	if (has_hit)
	{
	    addmsg(".  Defeated ");
	    has_hit = FALSE;
	}
	else
	{
	    if (!terse)
		addmsg("you have ");
	    addmsg("defeated ");
	}
	msg(mname);
    }
    /*
     * Do adjustments if he went up a level
     */
    check_level();
    if (fight_flush)
	flush_type();
}
