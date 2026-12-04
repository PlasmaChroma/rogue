/*
 * This file has all the code for the option command.  I would rather
 * this command were not necessary, but it is the only way to keep the
 * wolves off of my back.
 *
 * @(#)options.c	4.24 (Berkeley) 05/10/83
 *
 * Rogue: Exploring the Dungeons of Doom
 * Copyright (C) 1980-1983, 1985, 1999 Michael Toy, Ken Arnold and Glenn Wichman
 * All rights reserved.
 *
 * See the file LICENSE.TXT for full copyright and licensing information.
 */

#include <stdlib.h>
#include <curses.h>
#include "console.h"
#include <ctype.h>
#include <string.h>
#include "rogue.h"

#define	EQSTR(a, b, c)	(strncmp(a, b, c) == 0)

#define	NUM_OPTS	(sizeof optlist / sizeof (OPTION))

/*
 * description of an option and what to do with it
 */
struct optstruct {
    char	*o_name;	/* option name */
    char	*o_prompt;	/* prompt for interactive entry */
    void 	*o_opt;		/* pointer to thing to set */
				/* function to print value */
    void 	(*o_putfunc)(void *opt);
				/* function to get value interactively */
    int		(*o_getfunc)(void *opt, WINDOW *win);
};

typedef struct optstruct	OPTION;

void	pr_optname(OPTION *op);
static void	sync_sf(void);
static bool	sf_shown;	/* see_floor as last drawn on the map */

#ifdef ROGUE_SOUND
/*
 * Volume sliders.  o_opt points at one of these ids; the value itself
 * lives in the sound module.
 */
static int	slider_volume = 0, slider_ambience = 1, slider_music = 2,
		slider_effects = 3;
void	put_slider(void *vp);
int	get_slider(void *vp, WINDOW *win);
static int	slider_get(int id);
static void	slider_set(int id, int value);
/* the music's mood: Auto follows the depth, or one held throughout */
static int	music_depth_opt;	/* o_opt only; the value is the sound module's */
void	put_mdepth(void *vp);
int	get_mdepth(void *vp, WINDOW *win);
static const char *mdepth_name(void);
static void	mdepth_next(void);
/* the soundtrack style: Original or Gritty */
static int	music_style_opt;	/* o_opt only; the value is the sound module's */
void	put_mstyle(void *vp);
int	get_mstyle(void *vp, WINDOW *win);
static const char *mstyle_name(void);
static void	mstyle_next(void);
#endif

/*
 * On the Windows screen the options screen is a menu instead of a walk
 * through every prompt: click an option (or move to it with j/k or the
 * arrows and press Enter) to change it, and nothing moves on by itself
 * afterwards.  Sliders take only the mouse (click, drag, or the wheel);
 * "Save file" opens the Windows Save As dialog.  Keys are read through
 * opt_readchar(), which handles the mouse events.
 */
#if defined(ROGUE_SOUND) && defined(ROGUE_WIN_SCREEN)
#define OPT_MOUSE
static int	slider_hover = -1;	/* optlist index showing a hover hint */
static int	opt_current = -1;	/* optlist index of the selected line */
static int	opt_jump = -1;		/* clicked line to change next */
static int	opt_was_down;		/* mouse button state last time */
static int	opt_press_row = -1;	/* line the button went down on */
static bool	opt_editing;		/* typing into the current line */
static char	opt_readchar(void);
static void	opt_menu(void);
#else
#define opt_readchar()	readchar()
#endif

/* Counts use the same 1..255 range as Rogue's numbered commands. */
static void set_search_limit(const char *value, size_t length)
{
    int n = 0;
    for (size_t i = 0; i < length; ++i) {
        if (value[i] < '0' || value[i] > '9')
            return;
        n = n * 10 + value[i] - '0';
        if (n > 255)
            return;
    }
    if (n > 0)
        max_autosearch = n;
}

static void put_search_limit(void *unused)
{
    (void)unused;
    wprintw(hw, "%d", max_autosearch);
}

static int get_search_limit(void *unused, WINDOW *win)
{
    char value[MAXSTR] = "";
    (void)unused;
    int result = get_str(value, win);
    if (result == NORM)
        set_search_limit(value, strlen(value));
    return result;
}

OPTION	optlist[] = {
    {"terse",	 "Terse output",
		 &terse,	put_bool,	get_bool	},
    {"flush",	 "Flush typeahead during battle",
		 &fight_flush,	put_bool,	get_bool	},
    {"jump",	 "Show position only at end of run",
		 &jump,		put_bool,	get_bool	},
    {"seefloor", "Show the lamp-illuminated floor",
		 &see_floor,	put_bool,	get_sf		},
    {"passgo",	"Follow turnings in passageways",
		 &passgo,	put_bool,	get_bool	},
    {"tombstone", "Print out tombstone when killed",
		 &tombstone,	put_bool,	get_bool	},
    {"inven",	"Inventory style",
		 &inv_type,	put_inv_t,	get_inv_t	},
    {"name",	 "Name",
		 whoami,	put_str,	get_str		},
    {"fruit",	 "Fruit",
		 fruit,		put_str,	get_str		},
    {"autosearch", "Maximum Autosearch (x)",
		 &max_autosearch, put_search_limit, get_search_limit		},
#ifndef ROGUE_WIN_SCREEN
    {"file",	 "Save file",
		 file_name,	put_str,	get_str		},
#endif
#ifdef ROGUE_SOUND
    {"volume",	 "Master volume",
		 &slider_volume,	put_slider,	get_slider	},
    {"effects",	 "Effects volume",
		 &slider_effects,	put_slider,	get_slider	},
    {"ambience", "Ambience volume",
		 &slider_ambience,	put_slider,	get_slider	},
    {"music",	 "Music volume",
		 &slider_music,	put_slider,	get_slider	},
    {"musicdepth", "Music depth",
		 &music_depth_opt,	put_mdepth,	get_mdepth	},
    {"musicstyle", "Music style",
		 &music_style_opt,	put_mstyle,	get_mstyle	},
#endif
};

/*
 * option:
 *	Print and then set options from the terminal
 */

void
option()
{
    OPTION	*op;
    int		retval;

    wclear(hw);
    /*
     * Display current values of options
     */
    for (op = optlist; op <= &optlist[NUM_OPTS-1]; op++)
    {
	pr_optname(op);
	(*op->o_putfunc)(op->o_opt);
	waddch(hw, '\n');
    }
    /*
     * Set values
     */
    sf_shown = see_floor;
#ifdef OPT_MOUSE
    (void)retval;
    rogue_set_text_mouse(TRUE);		/* the whole screen takes the mouse */
    slider_hover = -1;
    opt_was_down = FALSE;
    opt_press_row = -1;
    opt_menu();
    rogue_text_highlight(-1, 0, 0);
    rogue_set_text_mouse(FALSE);
    opt_current = -1;
#else
    wmove(hw, 0, 0);
    for (op = optlist; op <= &optlist[NUM_OPTS-1]; op++)
    {
	pr_optname(op);
	retval = (*op->o_getfunc)(op->o_opt, hw);
	if (retval)
	{
	    if (retval == QUIT)
		break;
	    else if (op > optlist) {	/* MINUS */
		wmove(hw, (int)(op - optlist) - 1, 0);
		op -= 2;
	    }
	    else	/* trying to back up beyond the top */
	    {
		putchar('\007');
		wmove(hw, 0, 0);
		op--;
	    }
	}
    }
    wmove(hw, LINES - 1, 0);
    waddstr(hw, "--Press space to continue--");
    wrefresh(hw);
    wait_for(' ');
#endif
    /*
     * Switch back to original screen
     */
#ifdef ROGUE_SOUND
    snd_save_settings(sound_settings_file());
#endif
    save_opts_file();
    clearok(curscr, TRUE);
    touchwin(stdscr);
    after = FALSE;
}

/*
 * Options kept between games, in "rogue-options.ini" beside the save
 * file. Sound levels have their own settings file. ROGUEOPTS is read after this
 * file, so it still wins.
 */
static char *
opts_file()
{
    static char path[MAXSTR];

    strncpy(path, home, MAXSTR - 20);
    path[MAXSTR - 20] = '\0';
    strcat(path, "rogue-options.ini");
    return path;
}

void
load_opts_file(bool include_save_path)
{
    FILE *fp;
    char line[2 * MAXSTR], *end, *value;

    if ((fp = fopen(opts_file(), "r")) == NULL)
	return;
    while (fgets(line, sizeof line, fp) != NULL)
    {
	for (end = line + strlen(line); end > line && (end[-1] == '\n' || end[-1] == '\r'); )
	    *--end = '\0';
	value = strchr(line, '=');
	if (value == NULL)
	    continue;
	*value++ = '\0';
        if (strcmp(line, "macro") == 0) {
            size_t digits = strspn(value, "0123456789");
            if (strcmp(value + digits, "s") == 0)
                set_search_limit(digits ? value : "1", digits ? digits : 1);
            continue;
        }
	for (OPTION *op = optlist; op < optlist + NUM_OPTS; ++op)
	{
	    if (strcmp(line, op->o_name) != 0)
		continue;
	    if (op->o_putfunc == put_str && strlen(value) < MAXSTR &&
		(op->o_opt != file_name || (include_save_path && *value)) &&
		(op->o_opt != whoami || *value))
		strcpy(op->o_opt, value);
	    else if (op->o_putfunc == put_search_limit)
                set_search_limit(value, strlen(value));
	    else if (op->o_putfunc == put_bool &&
		     (strcmp(value, "1") == 0 || strcmp(value, "0") == 0))
		*(bool *)op->o_opt = *value == '1';
	    else if (op->o_putfunc == put_inv_t)
		for (int i = 0; i <= INV_CLEAR; ++i)
		    if (strcmp(value, inv_t_name[i]) == 0)
			inv_type = i;
	    break;
	}
    }
    fclose(fp);
}

void
save_opts_file()
{
    FILE *fp;

    if ((fp = fopen(opts_file(), "w")) == NULL)
	return;
    fprintf(fp, "# Rogue options kept between games\n");
    for (OPTION *op = optlist; op < optlist + NUM_OPTS; ++op)
    {
        if (op->o_putfunc == put_str)
	    fprintf(fp, "%s=%s\n", op->o_name, (char *)op->o_opt);
        else if (op->o_putfunc == put_search_limit)
            fprintf(fp, "%s=%d\n", op->o_name, max_autosearch);
	else if (op->o_putfunc == put_bool)
	    fprintf(fp, "%s=%d\n", op->o_name, *(bool *)op->o_opt != 0);
	else if (op->o_putfunc == put_inv_t)
	    fprintf(fp, "%s=%s\n", op->o_name, inv_t_name[inv_type]);
    }
    fclose(fp);
}

/*
 * pr_optname:
 *	Print out the option name prompt
 */

void
pr_optname(OPTION *op)
{
    if (op->o_putfunc == put_search_limit)
        wprintw(hw, "%s: ", op->o_prompt);
    else
        wprintw(hw, "%s (\"%s\"): ", op->o_prompt, op->o_name);
}

/*
 * put_bool
 *	Put out a boolean
 */

void
put_bool(void *b)
{
    waddstr(hw, *(bool *) b ? "True" : "False");
}

/*
 * put_str:
 *	Put out a string
 */

void
put_str(void *str)
{
    waddstr(hw, (char *) str);
}

/*
 * put_inv_t:
 *	Put out an inventory type
 */

void
put_inv_t(void *ip)
{
    waddstr(hw, inv_t_name[*(int *) ip]);
}

#ifdef ROGUE_SOUND
#define SLIDER_STEPS	20

static int
slider_get(int id)
{
    return id == slider_ambience ? snd_get_ambience_volume() :
	   id == slider_music ? snd_get_music_volume() :
	   id == slider_effects ? snd_get_effects_volume() : snd_get_volume();
}

static void
slider_set(int id, int value)
{
    if (id == slider_effects)
	snd_set_effects_volume(value);
    else if (id == slider_ambience)
	snd_set_ambience_volume(value);
    else if (id == slider_music)
	snd_set_music_volume(value);
    else
	snd_set_volume(value);
}

/*
 * sound_settings_file:
 *	Where the volume settings are kept: beside the save file
 */
char *
sound_settings_file()
{
    static char path[MAXSTR];

    strncpy(path, home, MAXSTR - 20);
    path[MAXSTR - 20] = '\0';
    strcat(path, "rogue-sound.ini");
    return path;
}

/*
 * Music depth: Auto, or one of the four moods held on every level.
 * The options screen cycles it; ROGUEOPTS takes musicdepth=deep.
 */
static const char *
mdepth_name(void)
{
    static const char *const shown[SND_DEPTHS] = {
	"Auto", "Shallow", "Deep", "Abyss", "Depths"
    };
    return shown[snd_get_music_depth()];
}

static void
mdepth_next(void)
{
    snd_set_music_depth((snd_get_music_depth() + 1) % SND_DEPTHS);
}

void
put_mdepth(void *vp)
{
    (void) vp;
    waddstr(hw, mdepth_name());
}

/* without a mouse: any key but Enter, Esc or '-' moves to the next one */
int
get_mdepth(void *vp, WINDOW *win)
{
    int oy, ox, c;

    (void) vp;
    getyx(win, oy, ox);
    for (;;)
    {
	wmove(win, oy, ox);
	waddstr(win, mdepth_name());
	wclrtoeol(win);
	waddstr(win, "   (any key: next, Enter: keep)");
	wmove(win, oy, ox);
	wrefresh(win);
	c = opt_readchar();
	if (c == '\n' || c == '\r' || c == ESCAPE || c == '-')
	    break;
	mdepth_next();
    }
    wmove(win, oy, ox);
    waddstr(win, mdepth_name());
    wclrtoeol(win);
    if (c == ESCAPE)
	return QUIT;
    if (c == '-')
	return MINUS;
    waddch(win, '\n');
    return NORM;
}

/*
 * Music style: Original or Gritty soundtrack.
 * The options screen toggles it; ROGUEOPTS takes musicstyle=gritty.
 */
static const char *
mstyle_name(void)
{
    static const char *const shown[SND_STYLES] = {
	"Original", "Gritty"
    };
    return shown[snd_get_music_style()];
}

static void
mstyle_next(void)
{
    snd_set_music_style((snd_get_music_style() + 1) % SND_STYLES);
    snd_save_settings(sound_settings_file());
}

void
put_mstyle(void *vp)
{
    (void) vp;
    waddstr(hw, mstyle_name());
}

int
get_mstyle(void *vp, WINDOW *win)
{
    int oy, ox, c;

    (void) vp;
    getyx(win, oy, ox);
    for (;;)
    {
	wmove(win, oy, ox);
	waddstr(win, mstyle_name());
	wclrtoeol(win);
	waddstr(win, "   (any key: next, Enter: keep)");
	wmove(win, oy, ox);
	wrefresh(win);
	c = opt_readchar();
	if (c == '\n' || c == '\r' || c == ESCAPE || c == '-')
	    break;
	mstyle_next();
    }
    wmove(win, oy, ox);
    waddstr(win, mstyle_name());
    wclrtoeol(win);
    if (c == ESCAPE)
	return QUIT;
    if (c == '-')
	return MINUS;
    waddch(win, '\n');
    return NORM;
}

/*
 * put_slider:
 *	Draw a volume as a bar, e.g. [##########----------]  50%
 */
void
put_slider(void *vp)
{
    int value = slider_get(*(int *) vp);
#ifdef OPT_MOUSE
    int row, col;
    getyx(hw, row, col);
    rogue_volume_slider(*(int *)vp, row, col + 1, SLIDER_STEPS, value);
    wprintw(hw, "%*s %3d%%", SLIDER_STEPS + 2, "", value);
#else
    int i;
    waddch(hw, '[');
    for (i = 0; i < SLIDER_STEPS; i++)
	waddch(hw, i < (value * SLIDER_STEPS + 50) / 100 ? '#' : '-');
    wprintw(hw, "] %3d%%", value);
#endif
}

/* set a slider, clamped, letting them hear the new effects level */
static void
slider_change(int id, int value)
{
    value = value < 0 ? 0 : value > 100 ? 100 : value;
    if (value == slider_get(id))
	return;
    slider_set(id, value);
    if (id == slider_volume || id == slider_effects)
	SOUND(SND_PICKUP);
}

/* first column of a slider's bar (just after the '[') */
static int
slider_bar_col(OPTION *op)
{
    return (int)(strlen(op->o_prompt) + strlen(op->o_name)) + 7 + 1;
}

/*
 * draw_slider_line:
 *	Redraw a slider's value on its own line of the options screen,
 *	with what a click would set it to if the mouse is over the bar
 *	(hover < 0: none), or the keyboard help without a mouse.
 */
static void
draw_slider_line(OPTION *op, int hover)
{
    int row = (int)(op - optlist);

    wmove(hw, row, slider_bar_col(op) - 1);
    put_slider(op->o_opt);
#ifdef OPT_MOUSE
    if (hover >= 0)
	wprintw(hw, "   click: %d%%", hover);
#else
    (void)hover;
    waddstr(hw, "   <- -> to adjust, Enter when done");
#endif
    wclrtoeol(hw);
}

#ifdef OPT_MOUSE
/* column where an option's value starts (after its 'Prompt ("name"): ') */
static int
opt_value_col(OPTION *op)
{
    if (op->o_putfunc == put_search_limit)
        return (int)strlen(op->o_prompt) + 2;
    return (int)(strlen(op->o_prompt) + strlen(op->o_name)) + 7;
}

/* last column of an option's line, for the hover highlight */
static int
opt_line_end(OPTION *op)
{
    int len;

    if (op->o_putfunc == put_slider)
	len = SLIDER_STEPS + 7;
    else if (op->o_putfunc == put_search_limit)
        len = 3;
    else if (op->o_putfunc == put_bool)
	len = 5;
    else if (op->o_putfunc == put_inv_t)
	len = (int) strlen(inv_t_name[*(int *) op->o_opt]);
    else if (op->o_putfunc == put_mdepth)
	len = (int) strlen(mdepth_name());
    else if (op->o_putfunc == put_mstyle)
	len = (int) strlen(mstyle_name());
    else
	len = (int) strlen((char *) op->o_opt);
    return opt_value_col(op) + (len < 5 ? 5 : len) - 1;
}

/* rewrite one option's value in place on the options screen */
static void
opt_redraw_value(OPTION *op)
{
    if (op->o_putfunc == put_slider)
    {
	draw_slider_line(op, -1);
	return;
    }
    wmove(hw, (int)(op - optlist), opt_value_col(op));
    (*op->o_putfunc)(op->o_opt);
    wclrtoeol(hw);
}

/* a line the keyboard can select (sliders take only the mouse) */
static bool
opt_selectable(int row)
{
    return row >= 0 && row < (int) NUM_OPTS && optlist[row].o_putfunc != put_slider;
}

/* a line changed by typing, or by the Save As dialog */
static bool
opt_is_text(OPTION *op)
{
    return op->o_putfunc == put_str || op->o_putfunc == put_search_limit;
}

/*
 * option_mouse:
 *	The mouse moved, clicked or wheeled on the options screen.  The
 *	hovered line gets a highlight; a click toggles a True/False option
 *	or cycles the inventory style; pressing or dragging on a slider's
 *	bar sets it and the wheel nudges it.  Clicking a text option (on
 *	release, so the Save As dialog never swallows the button-up) sets
 *	opt_jump and returns '\n', which ends any typing in progress; the
 *	menu then changes that option.  Otherwise returns 0.
 */
static char
option_mouse()
{
    OPTION *hit = NULL;
    int row, col, down, wheel, oy, ox, hover = -1, id, click, released, index;
    char key = 0;

    getyx(hw, oy, ox);
    rogue_text_mouse(&row, &col, &down, &wheel);
    click = down && !opt_was_down;
    released = !down && opt_was_down;
    opt_was_down = down;
    if (row >= 0 && row < (int) NUM_OPTS && col >= 0 && col <= opt_line_end(&optlist[row]) + 1)
	hit = &optlist[row];
    index = hit != NULL ? (int)(hit - optlist) : -1;
    if (click)
	opt_press_row = index;

    if (hit != NULL && hit->o_putfunc == put_slider)
    {
	id = *(int *) hit->o_opt;
	hover = rogue_volume_at_pointer(id);
	if (down && hover >= 0)
	    slider_change(id, hover);
	if (wheel != 0)
	    slider_change(id, slider_get(id) + wheel);
    }
    else if (hit != NULL && click && hit->o_putfunc == put_bool)
    {
	*(bool *) hit->o_opt = !*(bool *) hit->o_opt;
	if (hit->o_opt == &see_floor)
	    sync_sf();
	opt_redraw_value(hit);
    }
    else if (hit != NULL && click && hit->o_putfunc == put_inv_t)
    {
	inv_type = (inv_type + 1) % (INV_CLEAR + 1);
	opt_redraw_value(hit);
    }
    else if (hit != NULL && click && hit->o_putfunc == put_mdepth)
    {
	mdepth_next();
	opt_redraw_value(hit);
    }
    else if (hit != NULL && click && hit->o_putfunc == put_mstyle)
    {
	mstyle_next();
	opt_redraw_value(hit);
    }
    else if (hit != NULL && released && opt_press_row == index && opt_is_text(hit)
	     && !(opt_editing && index == opt_current))
	key = '\n', opt_jump = index;
    if (released)
	opt_press_row = -1;

    /* slider hover hint, then the highlight band (the selected line
       keeps it while the mouse is elsewhere) */
    if (slider_hover >= 0 && slider_hover != index)
	draw_slider_line(&optlist[slider_hover], -1);
    slider_hover = hit != NULL && hit->o_putfunc == put_slider ? index : -1;
    if (slider_hover >= 0)
	draw_slider_line(hit, down ? -1 : hover);
    if (hit != NULL)
	rogue_text_highlight(index, 0, opt_line_end(hit) + (slider_hover >= 0 ? 15 : 0));
    else if (opt_selectable(opt_current))
	rogue_text_highlight(opt_current, 0, opt_line_end(&optlist[opt_current]));
    else
	rogue_text_highlight(-1, 0, 0);
    wmove(hw, oy, ox);
    wrefresh(hw);
    return key;
}

/*
 * opt_readchar:
 *	readchar() for the options screen: handles mouse events itself
 *	and returns only real keys (or '\n' when a text option is clicked).
 */
static char
opt_readchar()
{
    char c;

    while ((c = readchar()) == ROGUE_MOUSE_KEY)
	if ((c = option_mouse()) != 0)
	    return c;
    return c;
}

/* show which line is selected */
static void
opt_select(int row)
{
    opt_current = row;
    rogue_text_highlight(row, 0, opt_line_end(&optlist[row]));
    wmove(hw, row, opt_value_col(&optlist[row]));
    wrefresh(hw);
}

/*
 * opt_activate:
 *	Change one option (Enter, or a click on a text option), then stay
 *	on it.  True/False flips, the inventory style cycles, "Save file"
 *	opens the Save As dialog, and the other text options are typed in
 *	place (Enter keeps the new text; Esc or Enter alone keeps the old).
 */
static void
opt_activate(int row)
{
    OPTION *op = &optlist[row];

    opt_select(row);
    if (op->o_putfunc == put_bool)
    {
	*(bool *) op->o_opt = !*(bool *) op->o_opt;
	if (op->o_opt == &see_floor)
	    sync_sf();
    }
    else if (op->o_putfunc == put_inv_t)
	inv_type = (inv_type + 1) % (INV_CLEAR + 1);
    else if (op->o_putfunc == put_mdepth)
	mdepth_next();
    else if (op->o_putfunc == put_mstyle)
	mstyle_next();
    else if (op->o_putfunc == put_search_limit)
    {
        wmove(hw, row, opt_value_col(op));
        wclrtoeol(hw);
        opt_editing = TRUE;
        get_search_limit(op->o_opt, hw);
        opt_editing = FALSE;
    }
    else if (opt_is_text(op))
    {
	char old[MAXSTR];

	strcpy(old, (char *) op->o_opt);
	wmove(hw, row, opt_value_col(op));
	wclrtoeol(hw);
	opt_editing = TRUE;
	if (get_str(op->o_opt, hw) == QUIT)
	    strcpy((char *) op->o_opt, old);
	opt_editing = FALSE;
    }
    opt_redraw_value(op);
    opt_select(row);
}

/*
 * opt_menu:
 *	The options screen as a menu.  j/k or the arrows move between the
 *	lines (sliders are skipped: they take the mouse), Enter changes the
 *	selected option, T/F and O/S/C set one directly, and Esc, Space or
 *	Q leaves.  Clicks are handled in option_mouse.
 */
static void
opt_menu()
{
    int cur = 0, row, step;
    char c;

    wmove(hw, (int) NUM_OPTS + 1, 0);
    waddstr(hw, "Click an option to change it; drag a bar or turn the wheel over it.\n");
    waddstr(hw, "Keys: j/k to move, Enter to change, Esc or Space when done.");
    for (;;)
    {
	opt_select(cur);
	opt_jump = -1;
	c = opt_readchar();
	if (opt_jump >= 0)		/* a text option was clicked */
	{
	    while (opt_jump >= 0)	/* (another click can end its typing) */
	    {
		cur = opt_jump;
		opt_jump = -1;
		opt_activate(cur);
	    }
	    continue;
	}
	step = 0;
	switch (c)
	{
	    case ESCAPE: case ' ': case 'q': case 'Q':
		return;
	    case 'k': case 'K': case '-':
		step = -1;
	    when 'j': case 'J': case '+':
		step = 1;
	    when '\n': case '\r':
		opt_activate(cur);
		while (opt_jump >= 0)
		{
		    cur = opt_jump;
		    opt_jump = -1;
		    opt_activate(cur);
		}
	    otherwise:
		if (c == '\0')
		    break;
		if (optlist[cur].o_putfunc == put_bool && strchr("tTfF", c) != NULL)
		{
		    *(bool *) optlist[cur].o_opt = c == 't' || c == 'T';
		    if (optlist[cur].o_opt == &see_floor)
			sync_sf();
		    opt_redraw_value(&optlist[cur]);
		}
		else if (optlist[cur].o_putfunc == put_inv_t && strchr("oOsScC", c) != NULL)
		{
		    inv_type = c == 'o' || c == 'O' ? INV_OVER :
			       c == 's' || c == 'S' ? INV_SLOW : INV_CLEAR;
		    opt_redraw_value(&optlist[cur]);
		}
	}
	for (row = cur + step; step != 0 && row >= 0 && row < (int) NUM_OPTS; row += step)
	    if (opt_selectable(row))
	    {
		cur = row;
		break;
	    }
    }
}
#endif

/*
 * get_slider:
 *	Adjust a volume with the arrow keys (or h/l; H/L for big steps).
 *	Changes are heard immediately.  Only for screens without a mouse:
 *	with one, sliders take the mouse alone (see option_mouse).
 */
int
get_slider(void *vp, WINDOW *win)
{
    OPTION *op;
    int id = *(int *) vp;
    int oy, ox, step, retval = NORM;

    for (op = optlist; op->o_opt != vp; op++)
	continue;
    getyx(win, oy, ox);
    for (;;)
    {
	draw_slider_line(op, -1);
	wmove(win, oy, ox);
	wrefresh(win);
	step = 0;
	switch (opt_readchar())
	{
	    case 'h': case '<': case ',':
		step = -1;
	    when 'l': case '>': case '.':
		step = 1;
	    when 'H':
		step = -20;
	    when 'L':
		step = 20;
	    when '\n':
	    case '\r':
		goto done;
	    when ESCAPE:
		retval = QUIT;
		goto done;
	    when '-':
		retval = MINUS;
		goto done;
	}
	if (step != 0)
	    slider_change(id, slider_get(id) + step);
    }
done:
    wmove(win, oy, ox);
    put_slider(vp);
    wclrtoeol(win);
    if (retval == NORM)
	waddch(win, '\n');
    return retval;
}
#endif

/*
 * get_bool:
 *	Allow changing a boolean option and print it out
 */
int
get_bool(void *vp, WINDOW *win)
{
    bool *bp = (bool *) vp;
    int oy, ox;
    bool op_bad;

    op_bad = TRUE;
    getyx(win, oy, ox);
    waddstr(win, *bp ? "True" : "False");
    while (op_bad)	
    {
	wmove(win, oy, ox);
	wrefresh(win);
	switch (opt_readchar())
	{
	    case 't':
	    case 'T':
		*bp = TRUE;
		op_bad = FALSE;
		break;
	    case 'f':
	    case 'F':
		*bp = FALSE;
		op_bad = FALSE;
		break;
	    case '\n':
	    case '\r':
		op_bad = FALSE;
		break;
	    case ESCAPE:
		return QUIT;
	    case '-':
		return MINUS;
	    default:
		wmove(win, oy, ox + 10);
		waddstr(win, "(T or F)");
	}
    }
    wmove(win, oy, ox);
    waddstr(win, *bp ? "True" : "False");
    waddch(win, '\n');
    return NORM;
}

/*
 * get_sf:
 *	Change value and handle transition problems from see_floor to
 *	!see_floor.
 */
int
get_sf(void *vp, WINDOW *win)
{
    bool	*bp = (bool *) vp;
    int		retval;

    sf_shown = see_floor;
    retval = get_bool(bp, win);
    if (retval == QUIT) return(QUIT);
    sync_sf();
    return(NORM);
}

/*
 * sync_sf:
 *	Bring the map in line with see_floor after it changed (by key or
 *	by a click on the options screen); safe to call when it didn't.
 */
static void
sync_sf()
{
    if (sf_shown == see_floor)
	return;
    if (!see_floor) {
	see_floor = TRUE;
	erase_lamp(&hero, proom);
	see_floor = FALSE;
    }
    else
	look(FALSE);
    sf_shown = see_floor;
}

/*
 * get_str:
 *	Set a string option
 */
#define MAXINP	50	/* max string to read from terminal or environment */

int
get_str(void *vopt, WINDOW *win)
{
    char *opt = (char *) vopt;
    char *sp;
    int oy, ox;
    int i;
    signed char c;
    static char buf[MAXSTR];

    getyx(win, oy, ox);
    wrefresh(win);
#ifdef ROGUE_WIN_SCREEN
    rogue_set_text_input(TRUE);
#endif
    /*
     * loop reading in the string, and put it in a temporary buffer
     */
    for (sp = buf; (c = opt_readchar()) != '\n' && c != '\r' && c != ESCAPE;
	wclrtoeol(win), wrefresh(win))
    {
	if (c == -1)
	    continue;
	else if (c == erasechar())	/* process erase character */
	{
	    if (sp > buf)
	    {
		sp--;
		for (i = (int) strlen(unctrl(*sp)); i; i--)
		    waddch(win, '\b');
	    }
	    continue;
	}
	else if (c == killchar())	/* process kill character */
	{
	    sp = buf;
	    wmove(win, oy, ox);
	    continue;
	}
	else if (sp == buf)
	{
	    if (c == '-' && win != stdscr)
		break;
	    else if (c == '~')
	    {
		strcpy(buf, home);
		waddstr(win, home);
		sp += strlen(home);
		continue;
	    }
	}
	if (sp >= &buf[MAXINP] || !(isprint(c) || c == ' '))
	    putchar(CTRL('G'));
	else
	{
	    *sp++ = c;
	    waddstr(win, unctrl(c));
	}
    }
#ifdef ROGUE_WIN_SCREEN
    rogue_set_text_input(FALSE);
#endif
    *sp = '\0';
    if (sp > buf)	/* only change option if something has been typed */
	strucpy(opt, buf, (int) strlen(buf));
    mvwprintw(win, oy, ox, "%s\n", opt);
    wrefresh(win);
    if (win == stdscr)
	mpos += (int)(sp - buf);
    if (c == '-')
	return MINUS;
    else if (c == ESCAPE)
	return QUIT;
    else
	return NORM;
}

/*
 * get_inv_t
 *	Get an inventory type name
 */
int
get_inv_t(void *vp, WINDOW *win)
{
    int *ip = (int *) vp;
    int oy, ox;
    bool op_bad;

    op_bad = TRUE;
    getyx(win, oy, ox);
    waddstr(win, inv_t_name[*ip]);
    while (op_bad)	
    {
	wmove(win, oy, ox);
	wrefresh(win);
	switch (opt_readchar())
	{
	    case 'o':
	    case 'O':
		*ip = INV_OVER;
		op_bad = FALSE;
		break;
	    case 's':
	    case 'S':
		*ip = INV_SLOW;
		op_bad = FALSE;
		break;
	    case 'c':
	    case 'C':
		*ip = INV_CLEAR;
		op_bad = FALSE;
		break;
	    case '\n':
	    case '\r':
		op_bad = FALSE;
		break;
	    case ESCAPE:
		return QUIT;
	    case '-':
		return MINUS;
	    default:
		wmove(win, oy, ox + 15);
		waddstr(win, "(O, S, or C)");
	}
    }
    mvwprintw(win, oy, ox, "%s\n", inv_t_name[*ip]);
    return NORM;
}
	

#ifdef MASTER
/*
 * get_num:
 *	Get a numeric option
 */
int
get_num(void *vp, WINDOW *win)
{
    short *opt = (short *) vp;
    int i;
    static char buf[MAXSTR];

    if ((i = get_str(buf, win)) == NORM)
	*opt = (short) atoi(buf);
    return i;
}
#endif

/*
 * parse_opts:
 *	Parse options from string, usually taken from the environment.
 *	The string is a series of comma seperated values, with booleans
 *	being stated as "name" (true) or "noname" (false), and strings
 *	being "name=....", with the string being defined up to a comma
 *	or the end of the entire option string.
 */

void
parse_opts(char *str)
{
    char *sp;
    OPTION *op;
    int len;
    char **i;
    char *start;

    while (*str)
    {
#ifdef ROGUE_WIN_SCREEN
        if (strncmp(str, "file=", 5) == 0) {
            str += strcspn(str, ",");
            if (*str) ++str;
            continue;
        }
#endif
	/*
	 * Get option name
	 */
	for (sp = str; isalpha(*sp); sp++)
	    continue;
	len = (int)(sp - str);
	/*
	 * Look it up and deal with it
	 */
	for (op = optlist; op <= &optlist[NUM_OPTS-1]; op++)
	    if (EQSTR(str, op->o_name, len))
	    {
		if (op->o_putfunc == put_bool)	/* if option is a boolean */
		    *(bool *)op->o_opt = TRUE;	/* NOSTRICT */
        else if (op->o_putfunc == put_search_limit)
        {
            if (*sp == '=')
                ++sp;
            size_t length = strcspn(sp, ",");
            set_search_limit(sp, length);
            sp += length;
        }
#ifdef ROGUE_SOUND
		else if (op->o_putfunc == put_slider)	/* volume=NN */
		{
		    for (str = sp; *str == '='; str++)
			continue;
		    slider_set(*(int *) op->o_opt, atoi(str));
		    for (sp = str; isdigit(*sp); sp++)
			continue;
		}
		else if (op->o_putfunc == put_mdepth)	/* musicdepth=deep */
		{
		    int d;

		    for (str = sp; *str == '='; str++)
			continue;
		    for (sp = str; isalpha(*sp); sp++)
			continue;
		    for (d = 0; d < SND_DEPTHS; d++)
			if ((int) strlen(snd_music_depth_name(d)) == (int)(sp - str)
			    && EQSTR(str, snd_music_depth_name(d), (int)(sp - str)))
			    snd_set_music_depth(d);
		}
		else if (op->o_putfunc == put_mstyle)	/* musicstyle=gritty */
		{
		    int s;

		    for (str = sp; *str == '='; str++)
			continue;
		    for (sp = str; isalpha(*sp); sp++)
			continue;
		    for (s = 0; s < SND_STYLES; s++)
			if ((int) strlen(snd_music_style_name(s)) == (int)(sp - str)
			    && EQSTR(str, snd_music_style_name(s), (int)(sp - str)))
			    snd_set_music_style(s);
		}
#endif
		else				/* string option */
		{
		    /*
		     * Skip to start of string value
		     */
		    for (str = sp + 1; *str == '='; str++)
			continue;
		    if (*str == '~')
		    {
			strcpy((char *) op->o_opt, home);	  /* NOSTRICT */
			start = (char *) op->o_opt + strlen(home);/* NOSTRICT */
			while (*++str == '/')
			    continue;
		    }
		    else
			start = (char *) op->o_opt;	/* NOSTRICT */
		    /*
		     * Skip to end of string value
		     */
		    for (sp = str + 1; *sp && *sp != ','; sp++)
			continue;
		    /*
		     * check for type of inventory
		     */
		    if (op->o_putfunc == put_inv_t)
		    {
			if (islower(*str))
			    *str = (char) toupper(*str);
			for (i = inv_t_name; i <= &inv_t_name[INV_CLEAR]; i++)
			    if (strncmp(str, *i, sp - str) == 0)
			    {
				inv_type = (int)(i - inv_t_name);
				break;
			    }
		    }
		    else
			strucpy(start, str, (int)(sp - str));
		}
		break;
	    }
	    /*
	     * check for "noname" for booleans
	     */
	    else if (op->o_putfunc == put_bool
	      && EQSTR(str, "no", 2) && EQSTR(str + 2, op->o_name, len - 2))
	    {
		*(bool *)op->o_opt = FALSE;	/* NOSTRICT */
		break;
	    }

	/*
	 * skip to start of next option name
	 */
	while (*sp && !isalpha(*sp))
	    sp++;
	str = sp;
    }
}

/*
 * strucpy:
 *	Copy string using unctrl for things
 */

void
strucpy(char *s1, char *s2, int len)
{
    if (len > MAXINP)
	len = MAXINP;
    while (len--)
    {
	if (isprint(*s2) || *s2 == ' ')
	    *s1++ = *s2;
	s2++;
    }
    *s1 = '\0';
}


void
apply_play_options(char *environment_options)
{
#ifdef ROGUE_WIN_SCREEN
    char active[MAXSTR];
    strcpy(active, file_name);
#endif
    load_opts_file(FALSE);
    if (environment_options)
        parse_opts(environment_options);
#ifdef ROGUE_WIN_SCREEN
    strcpy(file_name, active);
#endif
}
