/*
 * Rogue: Exploring the Dungeons of Doom
 * Copyright (C) 1980-1983, 1985, 1999 Michael Toy, Ken Arnold and Glenn Wichman
 * All rights reserved.
 *
 * See the file LICENSE.TXT for full copyright and licensing information.
 *
 * @(#)main.c	4.22 (Berkeley) 02/05/99
 */

#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <curses.h>
#include "console.h"
#include "rogue.h"

/*
 * main:
 *	The main program, of course
 */
int
main(int argc, char **argv, char **envp)
{
    char *env;
    int lowtime;

    md_init();

#ifdef MASTER
    /*
     * Check to see if he is a wizard
     */
    if (argc >= 2 && argv[1][0] == '\0')
	if (strcmp(PASSWD, md_crypt(md_getpass("wizard's password: "), "mT")) == 0)
	{
	    wizard = TRUE;
	    player.t_flags |= SEEMONST;
	    argv++;
	    argc--;
	}

#endif

    /*
     * get home and options from environment
     */

    char *documents = md_gethomedir();
#ifdef ROGUE_WIN_SCREEN
    if (!md_prepare_game_folder(documents, home, MAXSTR)) {
        rogue_console_prompt("Could not create or migrate the Rogue folder in Documents. Check folder permissions and retry.");
        return 1;
    }
#else
    strncpy(home, documents, MAXSTR);
#endif

    strcpy(file_name, home);
    strcat(file_name, "rogue.save");

    load_opts_file(TRUE);	/* saved options; ROGUEOPTS wins */

    if ((env = getenv("ROGUEOPTS")) != NULL)
	parse_opts(env);
    if (whoami[0] == '\0')
        strucpy(whoami, md_getusername(), (int) strlen(md_getusername()));
    lowtime = (int) time(NULL);
#ifdef MASTER
    if (wizard && getenv("SEED") != NULL)
	dnum = atoi(getenv("SEED"));
    else
#endif
	dnum = lowtime + md_getpid();
    seed = dnum;

#ifdef ROGUE_WIN_SCREEN
    /* Score-only launches bypass the run picker and never touch checkpoints. */
    if ((argc == 2 && !strcmp(argv[1], "-s")) ||
        (argc == 3 && !strcmp(argv[1], "-s") && !_stricmp(argv[2], "campaign"))) {
        selected_mode = argc == 3 ? MODE_CAMPAIGN : MODE_CLASSIC;
        open_score();
        noscore = TRUE;
        score(0, -1, 0);
        return 0;
    }
#else
    open_score();
#endif

	/* 
     * Drop setuid/setgid after opening the scoreboard file. 
     */ 

    md_normaluser();

    /*
     * check for print-score option
     */

	md_normaluser(); /* we drop any setgid/setuid priveldges here */

    if (argc == 2)
    {
#ifndef ROGUE_WIN_SCREEN
	if (strcmp(argv[1], "-s") == 0)
	{
	    noscore = TRUE;
	    score(0, -1, 0);
	    exit(0);
	}
	else
#endif
        if (strcmp(argv[1], "-d") == 0)
	{
#ifdef ROGUE_WIN_SCREEN
            open_score();
#endif
	    dnum = rnd(100);	/* throw away some rnd()s to break patterns */
	    while (--dnum)
		rnd(100);
	    purse = rnd(100) + 1;
	    level = rnd(100) + 1;
	    initscr();
	    getltchars();
	    death(death_monst());
	    exit(0);
	}
    }

    init_check();			/* check for legal startup */
#ifdef ROGUE_SOUND
    snd_load_settings(sound_settings_file());	/* saved volumes */
    snd_init_default();			/* silent no-op if no device/files */
    atexit(snd_shutdown);
    snd_title_music();			/* until the first level's music */
#endif
#ifdef ROGUE_WIN_SCREEN
    if (!choose_game_mode(home, file_name, MAXSTR))
        return 0;
    open_score();
    bool resume = prepare_close_save();
    if (argc == 2 && strcmp(argv[1], "-n") == 0 && resume) {
        rogue_console_prompt("This mode has a checkpoint. Resume and quit that run before starting another.");
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "-n") && strcmp(argv[1], "-r") &&
        _stricmp(argv[1], file_name)) {
        rogue_console_prompt("The requested path does not match the selected mode's save slot.");
        return 1;
    }
    char *restore_path = resume || (argc == 2 && !strcmp(argv[1], "-r")) ? "-r" : NULL;
    if (restore_path != NULL)
	if (!restore(restore_path, envp))
	{
	    rogue_console_prompt(" Restore failed   |   Press any key to close");
	    my_exit(1);
	}
#else
    if (argc == 2)
	if (!restore(argv[1], envp))	/* Note: restore will never return */
	    my_exit(1);
#endif
#ifdef MASTER
    if (wizard)
	rogue_printf("Hello %s, welcome to dungeon #%d", whoami, dnum);
    else
#endif
	rogue_printf("Hello %s, just a moment while I dig the dungeon...", whoami);
    fflush(stdout);

    initscr();				/* Start up cursor package */
    init_probs();			/* Set up prob tables for objects */
    init_player();
    init_names();			/* Set up names of scrolls */
    init_colors();			/* Set up colors of potions */
    init_stones();			/* Set up stone settings of rings */
    init_materials();			/* Set up materials of wands */
    setup();

    /*
     * The screen must be at least NUMLINES x NUMCOLS
     */
    if (LINES < NUMLINES || COLS < NUMCOLS)
    {
	rogue_printf("\nSorry, the screen must be at least %dx%d\n", NUMLINES, NUMCOLS);
	endwin();
	my_exit(1);
    }

    /*
     * Set up windows
     */
    hw = newwin(LINES, COLS, 0, 0);
    idlok(stdscr, TRUE);
    idlok(hw, TRUE);
#ifdef MASTER
    noscore = wizard;
#endif
    new_level();			/* Draw current level */
    /*
     * Start up daemons and fuses
     */
    start_daemon(runners, 0, AFTER);
    start_daemon(doctor, 0, AFTER);
    fuse(swander, 0, WANDERTIME, AFTER);
    start_daemon(stomach, 0, AFTER);
    playit();                           /* never returns */
}

/*
 * endit:
 *	Exit the program abnormally.
 */

void
endit(int sig)
{
    NOOP(sig);
    fatal("Okay, bye bye!\n");
}

/*
 * fatal:
 *	Exit the program, printing a message.
 */

void
fatal(char *s)
{
    mvaddstr(LINES - 2, 0, s);
    refresh();
    endwin();
    my_exit(0);
}

/*
 * rnd:
 *	Pick a very random number.
 */
int
rnd(int range)
{
    return range == 0 ? 0 : abs((int) RN) % range;
}

/*
 * roll:
 *	Roll a number of dice
 */
int 
roll(int number, int sides)
{
    int dtotal = 0;

    while (number--)
	dtotal += rnd(sides)+1;
    return dtotal;
}

/*
 * tstp:
 *	Handle stop and start signals
 */

void
tstp(int ignored)
{
    int y, x;
    int oy, ox;

	NOOP(ignored);

    /*
     * leave nicely
     */
    getyx(curscr, oy, ox);
    mvcur(0, COLS - 1, LINES - 1, 0);
    endwin();
    resetltchars();
    fflush(stdout);
	md_tstpsignal();

    /*
     * start back up again
     */
	md_tstpresume();
    raw();
    noecho();
    keypad(stdscr,1);
    playltchars();
    clearok(curscr, TRUE);
    wrefresh(curscr);
    getyx(curscr, y, x);
    mvcur(y, x, oy, ox);
    fflush(stdout);
    wmove(curscr, oy, ox);
}

/*
 * playit:
 *	The main loop of the program.  Loop until the game is over,
 *	refreshing things and looking at the proper times.
 */

void
playit()
{

    /*
     * set up defaults for slow terminals
     */

    if (baudrate() <= 1200)
    {
	terse = TRUE;
	jump = TRUE;
	see_floor = FALSE;
    }

    if (md_hasclreol())
	inv_type = INV_CLEAR;

    /*
     * parse environment declaration of options
     */
    /* Restore preferences after terminal defaults or loading an older save.
     * Keep the active save path chosen at startup. */
    apply_play_options(getenv("ROGUEOPTS"));


    oldpos = hero;
    oldrp = roomin(&hero);
#ifdef ROGUE_WIN_SCREEN
    rogue_set_close_handler(save_on_close);
#endif
    AMBIENCE(level);			/* new game or restored save */
#ifdef ROGUE_WIN_SCREEN
    if (!prepare_close_save()) checkpoint_turn(TRUE);
#endif
    while (playing) {
        command();
#ifdef ROGUE_WIN_SCREEN
        checkpoint_turn(FALSE);
#endif
    }
    endit(0);
}

/*
 * quit:
 *	Have player make certain, then exit.
 */

void
quit(int sig)
{
    int oy, ox;

    NOOP(sig);

    /*
     * Reset the signal in case we got here via an interrupt
     */
    if (!q_comm)
	mpos = 0;
    getyx(curscr, oy, ox);
    msg("really quit?");
    if (readchar() == 'y')
    {
	signal(SIGINT, leave);
#ifdef ROGUE_WIN_SCREEN
        rogue_set_close_handler(NULL);
        finish_mode_run(file_name, purse);
#endif
	clear();
	mvprintw(LINES - 2, 0, "You quit with %d gold pieces", purse);
	move(LINES - 1, 0);
	refresh();
	score(purse, 1, 0);
	my_exit(0);
    }
    else
    {
	move(0, 0);
	clrtoeol();
	status();
	move(oy, ox);
	refresh();
	mpos = 0;
	count = 0;
	to_death = FALSE;
    }
}

/*
 * leave:
 *	Leave quickly, but curteously
 */

void
leave(int sig)
{
    static char buf[BUFSIZ];

    NOOP(sig);

    setbuf(stdout, buf);	/* throw away pending output */

    if (!isendwin())
    {
	mvcur(0, COLS - 1, LINES - 1, 0);
	endwin();
    }

    rogue_putchar('\n');
    my_exit(0);
}

/*
 * shell:
 *	Let them escape for a while
 */

void
shell()
{
    /*
     * Set the terminal back to original mode
     */
    move(LINES-1, 0);
    refresh();
    endwin();
    resetltchars();
    rogue_putchar('\n');
    in_shell = TRUE;
    after = FALSE;
    fflush(stdout);
    /*
     * Fork and do a shell
     */
    md_shellescape();

#ifndef ROGUE_WIN_SCREEN
    rogue_printf("\n[Press return to continue]");
    fflush(stdout);
#endif
    noecho();
    raw();
    keypad(stdscr,1);
    playltchars();
    in_shell = FALSE;
#ifdef ROGUE_WIN_SCREEN
    refresh();
#else
    wait_for('\n');
#endif
    clearok(stdscr, TRUE);
}

/*
 * my_exit:
 *	Leave the process properly
 */

void
my_exit(int st)
{
    resetltchars();
    exit(st);
}

