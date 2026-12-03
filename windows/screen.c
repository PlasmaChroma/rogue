#include "display.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "../console.h"
#include "../rogue.h"

_Static_assert(display_pack_capacity >= MAXPACK, "Sidebar must fit every pack slot.");

struct rogue_window {
    int rows, cols, top, left, row, col, stride;
    int hide_cursor;
    chtype attributes;
    chtype *cells;
    WINDOW *child;
};

WINDOW *stdscr, *curscr;
int LINES = 24, COLS = 80;
static int ended = 1;
static int timeout_ms;

static chtype *cell_at(WINDOW *win, int row, int col)
{
    return win->cells + row * win->stride + col;
}

WINDOW *newwin(int rows, int cols, int y, int x)
{
    WINDOW *win = calloc(1, sizeof(*win));
    if (win == NULL || rows <= 0 || cols <= 0) {
        free(win);
        return NULL;
    }
    win->cells = malloc((size_t)rows * cols * sizeof(*win->cells));
    if (win->cells == NULL) {
        free(win);
        return NULL;
    }
    win->rows = rows;
    win->cols = win->stride = cols;
    win->top = y;
    win->left = x;
    werase(win);
    return win;
}

WINDOW *subwin(WINDOW *parent, int rows, int cols, int y, int x)
{
    int row = y - parent->top;
    int col = x - parent->left;
    if (parent->child || rows <= 0 || cols <= 0 || row < 0 || col < 0 ||
        row + rows > parent->rows || col + cols > parent->cols)
        return NULL;

    WINDOW *win = calloc(1, sizeof(*win));
    if (win == NULL)
        return NULL;
    win->rows = rows;
    win->cols = cols;
    win->stride = parent->stride;
    win->top = y;
    win->left = x;
    win->cells = cell_at(parent, row, col);
    parent->child = win;
    return win;
}

int delwin(WINDOW *win)
{
    free(win->child);
    free(win->cells);
    free(win);
    return 0;
}

WINDOW *initscr(void)
{
    stdscr = newwin(LINES, COLS, 0, 0);
    curscr = newwin(LINES, COLS, 0, 0);
    if (stdscr == NULL || curscr == NULL) {
        fputs("Could not allocate the Rogue screen.\n", stderr);
        exit(EXIT_FAILURE);
    }
    display_open(LINES, COLS, curscr->cells, describe_glyph);
    ended = 0;
    return stdscr;
}

int endwin(void)
{
    // Preserve the screen buffer so refresh() can resume after endwin().
    ended = 1;
    display_close();
    return 0;
}

int isendwin(void)
{
    return ended;
}

int wmove(WINDOW *win, int y, int x)
{
    if (y < 0 || y >= win->rows || x < 0 || x >= win->cols)
        return ERR;
    win->row = y;
    win->col = x;
    return 0;
}

int mvwin(WINDOW *win, int y, int x)
{
    if (y < 0 || x < 0 || y + win->rows > LINES || x + win->cols > COLS)
        return ERR;
    win->top = y;
    win->left = x;
    return 0;
}

static int has_status_line(void)
{
    static const char label[] = "Level:";
    for (size_t col = 0; col < sizeof(label) - 1; ++col)
        if ((*cell_at(curscr, STATLINE, (int)col) & A_CHARTEXT) != label[col])
            return 0;
    return 1;
}

static enum display_equipment equipment_slot(const THING *item)
{
    if (item == cur_weapon)
        return PACK_WEAPON;
    if (item == cur_armor)
        return PACK_ARMOR;
    if (item == cur_ring[LEFT])
        return PACK_LEFT_RING;
    if (item == cur_ring[RIGHT])
        return PACK_RIGHT_RING;
    return PACK_ITEM;
}

static void snapshot_inventory(struct display_status *status)
{
    // The shared naming routine uses the game's scratch buffer.
    char saved_prbuf[2 * MAXSTR];
    memcpy(saved_prbuf, prbuf, sizeof(saved_prbuf));
    bool describe = inv_describe;
    inv_describe = FALSE;
    for (int equipped = 1; equipped >= 0; --equipped) {
        for (THING *item = pack; item != NULL && status->item_count < display_pack_capacity;
             item = next(item)) {
            enum display_equipment slot = equipment_slot(item);
            if ((slot != PACK_ITEM) != equipped)
                continue;
            struct display_item *row = &status->items[status->item_count++];
            row->slot = item->o_packch;
            row->equipped = slot;
            snprintf(row->name, sizeof(row->name), "%s", inv_name(item, FALSE));
        }
    }
    inv_describe = describe;
    memcpy(prbuf, saved_prbuf, sizeof(saved_prbuf));
}

int wrefresh(WINDOW *win)
{
    if (ended) {
        display_open(LINES, COLS, curscr->cells, describe_glyph);
        ended = 0;
    }
    if (win != curscr) {
        for (int row = 0; row < win->rows; ++row)
            memcpy(cell_at(curscr, win->top + row, win->left), cell_at(win, row, 0),
                   (size_t)win->cols * sizeof(chtype));
        curscr->row = win->top + win->row;
        curscr->col = win->left + win->col;
        curscr->hide_cursor = win->hide_cursor;
    }
    int player_visible = win == stdscr || win == curscr;
    struct display_status status;
    struct display_status *hud = NULL;
    if (player_visible && max_hp > 0 && has_status_line()) {
        int xp_index = experience_level(pstats.s_exp) - 1;
        status = (struct display_status) {
            .dungeon_level = level,
            .gold = purse,
            .armor = 10 - (cur_armor != NULL ? cur_armor->o_arm : pstats.s_arm),
            .food = food_left,
            .hunger = hungry_state,
            .strength = pstats.s_str,
            .max_strength = max_stats.s_str,
            .hp = pstats.s_hpt,
            .hp_limit = max_hp,
            .level = pstats.s_lvl,
            .xp = pstats.s_exp,
            .xp_floor = xp_index > 0 ? e_levels[xp_index - 1] : 0,
            .xp_next = e_levels[xp_index]
        };
        snapshot_inventory(&status);
        hud = &status;
    }
    display_present(curscr->row, curscr->col, !curscr->hide_cursor,
                    player_visible ? hero.y : -1, player_visible ? hero.x : -1, hud);
    return 0;
}

int wclrtoeol(WINDOW *win)
{
    for (int col = win->col; col < win->cols; ++col)
        *cell_at(win, win->row, col) = ' ';
    return 0;
}

int werase(WINDOW *win)
{
    for (int row = 0; row < win->rows; ++row)
        for (int col = 0; col < win->cols; ++col)
            *cell_at(win, row, col) = ' ';
    return wmove(win, 0, 0);
}

int waddch(WINDOW *win, chtype ch)
{
    switch (ch & A_CHARTEXT) {
    case '\n':
        wclrtoeol(win);
        return wmove(win, win->row + 1, 0);
    case '\r':
        return wmove(win, win->row, 0);
    case '\b':
        if (win->col > 0)
            --win->col;
        return 0;
    case '\t': {
        int spaces = 8 - win->col % 8;
        while (spaces-- > 0)
            if (waddch(win, ' ') == ERR)
                return ERR;
        return 0;
    }
    default:
        *cell_at(win, win->row, win->col) =
            (ch & (A_CHARTEXT | A_STANDOUT)) | win->attributes;
        if (win->col + 1 < win->cols)
            ++win->col;
        else
            return wmove(win, win->row + 1, 0);
        return 0;
    }
}

int waddstr(WINDOW *win, const char *str)
{
    while (*str)
        if (waddch(win, (unsigned char)*str++) == ERR)
            return ERR;
    return 0;
}

static int format_into(WINDOW *win, const char *format, va_list args)
{
    char buffer[4096];
    int length = vsnprintf(buffer, sizeof(buffer), format, args);
    if (length < 0 || length >= sizeof(buffer))
        return ERR;
    return waddstr(win, buffer);
}

int wprintw(WINDOW *win, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = format_into(win, format, args);
    va_end(args);
    return result;
}

int mvwprintw(WINDOW *win, int y, int x, const char *format, ...)
{
    if (wmove(win, y, x) == ERR)
        return ERR;
    va_list args;
    va_start(args, format);
    int result = format_into(win, format, args);
    va_end(args);
    return result;
}

chtype winch(WINDOW *win)
{
    return *cell_at(win, win->row, win->col);
}

int getcury(WINDOW *win) { return win->row; }
int getcurx(WINDOW *win) { return win->col; }
int getmaxy(WINDOW *win) { return win->rows; }
int getmaxx(WINDOW *win) { return win->cols; }

int flushinp(void)
{
    display_flush_keys();
    return 0;
}

void leaveok(WINDOW *win, int enabled)
{
    win->hide_cursor = enabled;
}

void wstandout(WINDOW *win)
{
    win->attributes = A_STANDOUT;
}

void wstandend(WINDOW *win)
{
    win->attributes = 0;
}

int screen_getch(void)
{
    return ended ? _getch() : display_key(timeout_ms);
}

int wgetnstr(WINDOW *win, char *str, int limit)
{
    int length = 0;
    wrefresh(win);
    rogue_set_text_input(1);
    for (;;) {
        int key = getch();
        if (key == '\r' || key == '\n')
            break;
        if (key == '\b' && length > 0)
            --length;
        if (key >= 32 && key <= 126 && length < limit)
            str[length++] = (char)key;
    }
    rogue_set_text_input(0);
    str[length] = '\0';
    return 0;
}

void halfdelay(int tenths)
{
    timeout_ms = tenths * 100;
}

const char *unctrl(chtype ch)
{
    static char text[3];
    unsigned int c = ch & A_CHARTEXT;
    if (c < 32 || c == 127) {
        text[0] = '^';
        text[1] = c == 127 ? '?' : (char)(c + '@');
        text[2] = '\0';
    } else {
        text[0] = (char)c;
        text[1] = '\0';
    }
    return text;
}
