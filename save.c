/*
 * save and restore routines
 *
 * @(#)save.c	4.33 (Berkeley) 06/01/83
 *
 * Rogue: Exploring the Dungeons of Doom
 * Copyright (C) 1980-1983, 1985, 1999 Michael Toy, Ken Arnold and Glenn Wichman
 * All rights reserved.
 *
 * See the file LICENSE.TXT for full copyright and licensing information.
 */

#include <stdlib.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <errno.h>
#include <signal.h>
#include <string.h>
#ifdef ROGUE_WIN_SCREEN
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include "windows/checkpoint.h"
#endif
#include <curses.h>
#include "console.h"
#include "rogue.h"
#include "score.h"

typedef struct stat STAT;

extern char version[], encstr[];

static STAT sbuf;
#ifdef ROGUE_WIN_SCREEN
static const char swap_save_tag[] = ROGUE_SWAP_SAVE_TAG;
#endif

static bool
write_save(FILE *savef)
{
    char dimensions[80] = {0};
    size_t version_size = strlen(version) + 1;
    snprintf(dimensions, sizeof(dimensions), "%d x %d\n", LINES, COLS);

#ifdef ROGUE_WIN_SCREEN
    long game = checkpoint_begin(savef, weapon_swap_slot());
    if (game < 0) return FALSE;
#endif
    if (encwrite(version, version_size, savef) != version_size ||
	encwrite(dimensions, sizeof(dimensions), savef) != sizeof(dimensions) ||
	rs_save_file(savef) != 0)
	return FALSE;
#ifdef ROGUE_WIN_SCREEN
    return checkpoint_finish(savef, game);
#else
    return TRUE;
#endif
}

#ifdef ROGUE_WIN_SCREEN
bool
prepare_close_save(void)
{
    struct stat info;
    return *file_name && (stat(file_name, &info) == 0 || errno != ENOENT);
}

const char *
save_on_close(void)
{
    char temporary[MAXSTR];

    if (!*file_name)
	return "No save slot is configured.";
    int length = snprintf(temporary, sizeof(temporary), "%s.checkpoint.tmp", file_name);
    if (length < 0 || (size_t)length >= sizeof(temporary))
	return "The save path is too long.";

    FILE *savef = fopen(temporary, "wb");
    if (savef == NULL)
	return "Could not create a temporary save. The game is still open.";

    /* Command-loop input state cannot be resumed at an in-progress prompt. */
    int repeat_count = count;
    bool was_running = running;
    bool was_fighting = to_death;
    count = 0;
    running = FALSE;
    to_death = FALSE;
    bool written = write_save(savef);
    count = repeat_count;
    running = was_running;
    to_death = was_fighting;
    if (fflush(savef) != 0 || _commit(_fileno(savef)) != 0)
        written = FALSE;
    if (fclose(savef) != 0)
	written = FALSE;
    if (!written)
    {
	remove(temporary);
	return "Could not write the save. The game is still open.";
    }

    /* Older manual saves were marked read-only. */
    DWORD attrs = GetFileAttributesA(file_name);
    int readonly = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY);
    if (readonly)
        SetFileAttributesA(file_name, attrs & ~FILE_ATTRIBUTE_READONLY);
    if (!MoveFileExA(temporary, file_name, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (readonly) SetFileAttributesA(file_name, attrs);
        remove(temporary);
        return "Could not replace the checkpoint. The previous save is intact.";
    }
    return NULL;
}

void checkpoint_turn(bool initial)
{
    static unsigned elapsed;
    static bool reported;
    if (!initial && ++elapsed < 100)
        return;
    elapsed = 0;
    const char *error = save_on_close();
    if (error && !reported)
        msg("Autosave failed: %s", error);
    reported = error != NULL;
}

#endif

/*
 * save_game:
 *	Implement the "save game" command
 */

void
save_game()
{
#ifdef ROGUE_WIN_SCREEN
    if (selected_mode != MODE_NONE) {
        mpos = 0;
        count = 0;
        msg("Save and quit? [y/N]");
        int answer = readchar();
        msg("");
        if (answer != 'y' && answer != 'Y') {
            refresh();
            return;
        }
        const char *error = save_on_close();
        if (error) { msg("%s", error); return; }
        my_exit(0);
    }
#endif
    FILE *savef;
    int c;
    auto char buf[MAXSTR];

    /*
     * get file name
     */
    mpos = 0;
over:
    if (file_name[0] != '\0')
    {
	for (;;)
	{
	    msg("save file (%s)? ", file_name);
	    c = readchar();
	    mpos = 0;
	    if (c == ESCAPE)
	    {
		msg("");
		return;
	    }
	    else if (c == 'n' || c == 'N' || c == 'y' || c == 'Y')
		break;
	    else
		msg("please answer Y or N");
	}
	if (c == 'y' || c == 'Y')
	{
	    addstr("Yes\n");
	    refresh();
	    strcpy(buf, file_name);
	    goto gotfile;
	}
    }

    do
    {
	mpos = 0;
	msg("file name: ");
	buf[0] = '\0';
	if (get_str(buf, stdscr) == QUIT)
	{
quit_it:
	    msg("");
	    return;
	}
	mpos = 0;
gotfile:
	/*
	 * test to see if the file exists
	 */
	if (stat(buf, &sbuf) >= 0)
	{
	    for (;;)
	    {
		msg("File exists.  Do you wish to overwrite it?");
		mpos = 0;
		if ((c = readchar()) == ESCAPE)
		    goto quit_it;
		if (c == 'y' || c == 'Y')
		    break;
		else if (c == 'n' || c == 'N')
		    goto over;
		else
		    msg("Please answer Y or N");
	    }
	    msg("file name: %s", buf);
	    md_unlink(buf);
	}
	if ((savef = fopen(buf, "w")) == NULL)
	    msg("%s", strerror(errno));
    } while (savef == NULL);

    strcpy(file_name, buf);
    save_file(savef);
    /* NOTREACHED */
}

/*
 * auto_save:
 *	Automatically save a file.  This is used if a HUP signal is
 *	recieved
 */

void
auto_save(int sig)
{
    FILE *savef;
    NOOP(sig);

    md_ignoreallsignals();
#ifdef ROGUE_WIN_SCREEN
    if (selected_mode != MODE_NONE) {
        const char *error = save_on_close();
        exit(error ? 1 : 0);
    }
#endif
    if (file_name[0] != '\0' && ((savef = fopen(file_name, "w")) != NULL ||
	(md_unlink_open_file(file_name, savef) >= 0 && (savef = fopen(file_name, "w")) != NULL)))
	    save_file(savef);
    exit(0);
}

/*
 * save_file:
 *	Write the saved game on the file
 */

void
save_file(FILE *savef)
{
    mvcur(0, COLS - 1, LINES - 1, 0); 
    rogue_putchar('\n');
    endwin();
    resetltchars();
    md_chmod(file_name, 0400);
    write_save(savef);
    fflush(savef);
    fclose(savef);
    exit(0);
}

/*
 * restore:
 *	Restore a saved game from a file with elaborate checks for file
 *	integrity from cheaters
 */
bool
restore(char *file, char **envp)
{
    FILE *inf;
    extern char **environ;
    char buf[MAXSTR];
    char path[MAXSTR];
    STAT sbuf2;
    int lines, cols;
    bool screen_started = FALSE;
    size_t version_size = strlen(version) + 1;

    if (strcmp(file, "-r") == 0)
	file = file_name;

    md_tstphold();

    if (strlen(file) >= MAXSTR)
    {
	rogue_printf("Save file path is too long.\n");
	md_tstpresume();
	return FALSE;
    }
    strcpy(path, file);
    file = path;
    inf = fopen(file, "rb");
    if (inf == NULL)
    {
#ifdef ROGUE_WIN_SCREEN
	rogue_printf("%s: %s\n", file, strerror(errno));
#else
	perror(file);
#endif
	md_tstpresume();
	return FALSE;
    }

#ifdef MASTER
    if (!wizard)
#endif
	if (stat(file, &sbuf2) != 0 || sbuf2.st_nlink != 1 || is_symlink(file))
	{
	    rogue_printf("Cannot restore from a missing or linked file.\n");
	    goto bad_save;
	}

#ifdef ROGUE_WIN_SCREEN
    struct checkpoint checkpoint;
    if (!checkpoint_open(inf, &checkpoint)) goto incomplete;
#endif
    if (encread(buf, version_size, inf) != version_size)
	goto incomplete;
    if (memcmp(buf, version, version_size) != 0)
    {
	rogue_printf("Sorry, saved game is out of date.\n");
	goto bad_save;
    }
    if (encread(buf, 80, inf) != 80)
	goto incomplete;
    buf[80] = '\0';
    if (sscanf(buf, "%9d x %9d", &lines, &cols) != 2 || lines <= 0 || cols <= 0)
	goto incomplete;

    initscr();
    screen_started = TRUE;
    keypad(stdscr, 1);

    if (lines > LINES)
    {
        rogue_printf("Sorry, original game was played on a screen with %d lines.\n",lines);
        rogue_printf("Current screen only has %d lines. Unable to restore game\n",LINES);
        goto bad_save;
    }
    if (cols > COLS)
    {
        rogue_printf("Sorry, original game was played on a screen with %d columns.\n",cols);
        rogue_printf("Current screen only has %d columns. Unable to restore game\n",COLS);
        goto bad_save;
    }

    hw = newwin(LINES, COLS, 0, 0);
    setup();

    if (rs_restore_file(inf) != 0)
	goto incomplete;
#ifdef ROGUE_WIN_SCREEN
#ifndef MASTER
    /* Older Campaign checkpoints disabled scoring solely to protect Classic. */
    if (selected_mode == MODE_CAMPAIGN) noscore = FALSE;
#endif
    char trailer[sizeof(swap_save_tag)];
    if (checkpoint.game) {
        if (ftell(inf) != checkpoint.game_end) goto incomplete;
        if (checkpoint.swap) set_weapon_swap_slot(checkpoint.swap);
    } else if (encread(trailer, sizeof(trailer), inf) == sizeof(trailer) &&
	memcmp(trailer, swap_save_tag, sizeof(trailer) - 1) == 0)
	set_weapon_swap_slot(trailer[sizeof(trailer) - 1]);
#endif
    if (pstats.s_hpt <= 0)
    {
	rogue_printf("\n\"He's dead, Jim\"\n");
	goto bad_save;
    }

#ifdef ROGUE_WIN_SCREEN
    fclose(inf);
    inf = NULL;
#else
    /* Traditional Unix restores consume the checkpoint. */
#ifdef MASTER
    if (wizard)
	fclose(inf);
    else
#endif
    {
	int result = md_unlink_open_file(file, inf);
#ifndef _WIN32
	fclose(inf);
#endif
	inf = NULL;
	if (result < 0)
	{
	    rogue_printf("Cannot unlink file\n");
	    goto bad_save;
	}
    }
#endif
    mpos = 0;
    clearok(stdscr, TRUE);
	md_tstpresume();

    environ = envp;
    strcpy(file_name, file);
    clearok(curscr, TRUE);
    srand(md_getpid());
    msg("file name: %s", file);
    playit();
    /*NOTREACHED*/
    return(0);

incomplete:
    rogue_printf("Saved game is incomplete or invalid.\n");
bad_save:
    if (inf != NULL)
	fclose(inf);
    if (screen_started)
    {
	endwin();
	resetltchars();
    }
    md_tstpresume();
    return FALSE;
}

/*
 * encwrite:
 *	Perform an encrypted write
 */

size_t
encwrite(char *start, size_t size, FILE *outf)
{
    char *e1, *e2, fb;
    int temp;
    extern char statlist[];
    size_t o_size = size;
    e1 = encstr;
    e2 = statlist;
    fb = 0;

    while(size)
    {
	if (putc(*start++ ^ *e1 ^ *e2 ^ fb, outf) == EOF)
            break;

	temp = *e1++;
	fb = fb + ((char) (temp * *e2++));
	if (*e1 == '\0')
	    e1 = encstr;
	if (*e2 == '\0')
	    e2 = statlist;
	size--;
    }

    return(o_size - size);
}

/*
 * encread:
 *	Perform an encrypted read
 */
static void
decode_bytes(char *start, size_t size)
{
    char *e1, *e2, fb;
    int temp;
    extern char statlist[];

    fb = 0;


    e1 = encstr;
    e2 = statlist;

    while (size--)
    {
	*start++ ^= *e1 ^ *e2 ^ fb;
	temp = *e1++;
	fb = fb + (char)(temp * *e2++);
	if (*e1 == '\0')
	    e1 = encstr;
	if (*e2 == '\0')
	    e2 = statlist;
    }


}

size_t
encread(char *start, size_t size, FILE *inf)
{
    size_t bytes_read = fread(start, 1, size, inf);
    decode_bytes(start, bytes_read);
    return bytes_read;
}

#ifdef ROGUE_WIN_SCREEN
/* Historical Windows scores expand LF to CRLF. Undo that translation while
 * treating an encrypted 0x1a as data, even when it occurs inside a name. */
static size_t read_score_field(char *dst, size_t size, FILE *fp)
{
    size_t n = 0;
    while (n < size) {
        int ch = fgetc(fp);
        if (ch == EOF) break;
        if (ch == '\r') {
            int next_byte = fgetc(fp);
            if (next_byte == '\n') ch = next_byte;
            else if (next_byte != EOF) ungetc(next_byte, fp);
        }
        dst[n++] = (char)ch;
    }
    decode_bytes(dst, n);
    return n;
}
#else
#define read_score_field encread
#endif

static char scoreline[100];
/*
 * read_scrore
 *	Read in the score file
 */
void
rd_score(SCORE *top_ten)
{
    unsigned int i;
    if (!scoreboard) return;
    rewind(scoreboard);
#ifdef ROGUE_WIN_SCREEN
    int old_mode = _setmode(_fileno(scoreboard), _O_BINARY);
    if (old_mode == -1) return;
#endif
    for (i = 0; i < numscores; ++i)
    {
        if (read_score_field(top_ten[i].sc_name, MAXSTR, scoreboard) != MAXSTR ||
            read_score_field(scoreline, sizeof scoreline, scoreboard) != sizeof scoreline)
            break;
        scoreline[sizeof scoreline - 1] = 0;
        sscanf(scoreline, " %u %d %u %hu %d %x \n",
            &top_ten[i].sc_uid, &top_ten[i].sc_score,
            &top_ten[i].sc_flags, &top_ten[i].sc_monster,
            &top_ten[i].sc_level, &top_ten[i].sc_time);
    }

    rewind(scoreboard);
#ifdef ROGUE_WIN_SCREEN
    _setmode(_fileno(scoreboard), old_mode);
#endif

}

/*
 * write_scrore
 *	Read in the score file
 */
void
wr_score(SCORE *top_ten)
{
    unsigned int i;

	if (scoreboard == NULL)
		return;

	rewind(scoreboard);

    for(i = 0; i < numscores; i++)
    {
          memset(scoreline,0,100);
          encwrite(top_ten[i].sc_name, MAXSTR, scoreboard);
          sprintf(scoreline, " %u %d %u %hu %d %x \n",
              top_ten[i].sc_uid, top_ten[i].sc_score,
              top_ten[i].sc_flags, top_ten[i].sc_monster,
              top_ten[i].sc_level, top_ten[i].sc_time);
          encwrite(scoreline,100,scoreboard);
    }

	rewind(scoreboard); 
}
