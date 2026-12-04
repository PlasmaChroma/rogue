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
static char recent_zap;

static const char directions[] = "ykuh.lbjn";

static chtype *cell_at(WINDOW *win, int row, int col)
{
    return win->cells + row * win->stride + col;
}

static int direction_index(int dy, int dx)
{
    return 3 * (1 + (dy > 0) - (dy < 0)) + 1 + (dx > 0) - (dx < 0);
}

char screen_map_direction(int row, int col)
{
    int dy = row - hero.y;
    int dx = col - hero.x;
    if ((dy == 0 && dx == 0) || (dy != 0 && dx != 0 && abs(dy) != abs(dx)))
        return 0;
    return directions[direction_index(dy, dx)];
}

void rogue_remember_zap(char slot)
{
    recent_zap = slot;
}

static int map_bounds(int row, int col)
{
    return row > 0 && row < NUMLINES - 1 && col >= 0 && col < NUMCOLS;
}

static int map_glyph(int row, int col)
{
    return *cell_at(curscr, row, col) & A_CHARTEXT;
}

static int monster_glyph(int glyph)
{
    return glyph >= 'A' && glyph <= 'Z';
}

static int clear_shot(int row, int col)
{
    int dy = (row > hero.y) - (row < hero.y);
    int dx = (col > hero.x) - (col < hero.x);
    for (int y = hero.y + dy, x = hero.x + dx; y != row || x != col; y += dy, x += dx) {
        int glyph = map_glyph(y, x);
        if (!step_ok(glyph) || glyph == DOOR)
            return 0;
    }
    return 1;
}

static char first_map_step(int row, int col)
{
    char first[NUMLINES][NUMCOLS] = {{0}};
    coord queue[NUMLINES * NUMCOLS];
    size_t head = 0, tail = 0;
    int preferred = direction_index(row - hero.y, col - hero.x);
    queue[tail++] = hero;
    first[hero.y][hero.x] = '.';

    while (head < tail) {
        coord current = queue[head++];
        for (int i = 0; i < 9; ++i) {
            int direction = (preferred + i) % 9;
            int dy = direction / 3 - 1, dx = direction % 3 - 1;
            int y = current.y + dy, x = current.x + dx;
            if (!map_bounds(y, x) || first[y][x])
                continue;
            int destination = y == row && x == col;
            int glyph = map_glyph(y, x);
            if ((!step_ok(glyph) && !(destination && monster_glyph(glyph))) ||
                (glyph == TRAP && !destination))
                continue;
            if (dy && dx) {
                int horizontal = map_glyph(current.y, x);
                int vertical = map_glyph(y, current.x);
                if ((!step_ok(horizontal) && !monster_glyph(horizontal)) ||
                    (!step_ok(vertical) && !monster_glyph(vertical)))
                    continue;
            }
            char previous = first[current.y][current.x];
            first[y][x] = previous == '.' ? directions[direction] : previous;
            if (destination)
                return first[y][x];
            queue[tail++] = (coord){x, y};
        }
    }
    return 0;
}

struct display_map_action screen_map_action(int row, int col)
{
    struct display_map_action none = {0};
    if (!map_bounds(row, col) || !map_bounds(hero.y, hero.x) ||
        (row == hero.y && col == hero.x))
        return none;
    int glyph = map_glyph(row, col);
    int monster = monster_glyph(glyph) && moat(row, col) != NULL;
    int adjacent = abs(row - hero.y) <= 1 && abs(col - hero.x) <= 1;
    if (monster) {
        char direction = screen_map_direction(row, col);
        if (direction && clear_shot(row, col)) {
            if (last_comm == 'z' && recent_zap &&
                abs(row - hero.y) <= BOLT_LENGTH && abs(col - hero.x) <= BOLT_LENGTH) {
                for (THING *item = pack; item != NULL; item = next(item))
                    if (item->o_type == STICK && item->o_packch == recent_zap)
                        return (struct display_map_action){'z', direction, recent_zap, "Repeat zap"};
            }
            if (cur_weapon != NULL && cur_weapon->o_type == WEAPON &&
                cur_weapon->o_which == BOW) {
                for (THING *item = pack; item != NULL; item = next(item))
                    if (item->o_type == WEAPON && (item->o_flags & ISMISL) &&
                        item->o_launch == BOW)
                        return (struct display_map_action){'t', direction, item->o_packch, "Shoot"};
            }
        }
    } else if (!step_ok(glyph))
        return none;

    char step = first_map_step(row, col);
    if (!step)
        return none;
    const char *hint = monster && adjacent && step == screen_map_direction(row, col) ?
        "Attack" : "Move toward";
    return (struct display_map_action){step, 0, 0, hint};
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
    if (!ended && stdscr) return stdscr;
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
        if ((*cell_at(curscr, STATLINE, (int)col) & A_CHARTEXT) != (chtype)label[col])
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

static enum item_action inventory_action(const THING *item, enum display_equipment equipped)
{
    switch (item->o_type) {
    case FOOD: return ITEM_EAT;
    case POTION: return ITEM_DRINK;
    case SCROLL: return ITEM_READ;
    case ARMOR: return equipped == PACK_ARMOR ? ITEM_REMOVE_ARMOR : ITEM_WEAR;
    case RING: return equipped == PACK_ITEM ? ITEM_PUT_ON : ITEM_REMOVE_RING;
    case STICK: return ITEM_ZAP;
    case WEAPON:
        if (equipped == PACK_WEAPON)
            return ITEM_NO_ACTION;
        if (item->o_which == ARROW || item->o_which == DART || item->o_which == SHIRAKEN)
            return ITEM_THROW;
        return ITEM_WIELD;
    default: return ITEM_NO_ACTION;
    }
}

static int equipment_icon(int type, int subtype)
{
    if (type != WEAPON)
        return type;
    switch (subtype) {
        case BOW: return display_bow_icon;
        case MACE: return display_mace_icon;
        case ARROW: return display_arrow_icon;
        case DAGGER: return display_dagger_icon;
        case TWOSWORD: return display_twosword_icon;
        case DART: return display_dart_icon;
        case SHIRAKEN: return display_star_icon;
        case SPEAR: return display_spear_icon;
        default: return type;
    }
}

void rogue_show_swing(int dr, int dc, int type, int subtype)
{
    display_swing(dr, dc, equipment_icon(type, subtype), type);
}

enum inventory_group { WIELDED, TAB_TARGET, OTHER_EQUIPPED, PACK_CONTENTS };

static enum inventory_group inventory_group_for(THING *item, enum display_equipment slot, char swap)
{
    if (slot == PACK_WEAPON) return WIELDED;
    if (swap && item->o_packch == swap) return TAB_TARGET;
    return slot == PACK_ITEM ? PACK_CONTENTS : OTHER_EQUIPPED;
}

const char *screen_inventory_look(char slot)
{
    static char label[sizeof("Look: ") + MAXSTR];
    for (THING *item = pack; item; item = next(item)) {
        if (item->o_packch != slot) continue;
        char scratch[2 * MAXSTR];
        memcpy(scratch, prbuf, sizeof scratch);
        bool previous = inv_describe;
        inv_describe = TRUE;
        snprintf(label, sizeof label, "Look: %s", inv_name(item, FALSE));
        inv_describe = previous;
        memcpy(prbuf, scratch, sizeof scratch);
        return label;
    }
    return NULL;
}

static void snapshot_inventory(struct display_status *status)
{
    int current_armor_class = cur_armor != NULL ? cur_armor->o_arm : pstats.s_arm;
    // The shared naming routine uses the game's scratch buffer.
    char saved_prbuf[2 * MAXSTR];
    memcpy(saved_prbuf, prbuf, sizeof(saved_prbuf));
    bool describe = inv_describe;
    inv_describe = FALSE;
    for (int group_index = WIELDED; group_index <= PACK_CONTENTS; ++group_index) {
        for (THING *item = pack; item != NULL && status->item_count < display_pack_capacity;
             item = next(item)) {
            enum display_equipment slot = equipment_slot(item);
            if (inventory_group_for(item, slot, status->swap_weapon) != group_index)
                continue;
            struct display_item *row = &status->items[status->item_count++];
            row->slot = item->o_packch;
            row->glyph = (char)item->o_type;
            row->icon = equipment_icon(item->o_type, item->o_which);
            row->equipped = slot;
            row->action = inventory_action(item, slot);
            row->armor_comparison = ARMOR_UNMARKED;
            if (row->action == ITEM_WEAR) {
                if (!(item->o_flags & ISKNOW))
                    row->armor_comparison = ARMOR_UNKNOWN;
                else if (item->o_arm < current_armor_class)
                    row->armor_comparison = ARMOR_UPGRADE;
            }
            snprintf(row->name, sizeof(row->name), "%s", inv_name(item, FALSE));
        }
    }
    inv_describe = describe;
    memcpy(prbuf, saved_prbuf, sizeof(saved_prbuf));
}

static int item_glyph(int glyph)
{
    switch (glyph) {
    case GOLD: case POTION: case SCROLL: case FOOD: case WEAPON: case ARMOR:
    case AMULET: case RING: case STICK:
        return 1;
    default:
        return 0;
    }
}

static int sighting_order(const void *left, const void *right)
{
    const struct display_sighting *a = left, *b = right;
    if (a->enemy != b->enemy) return b->enemy - a->enemy;
    if (a->distance != b->distance) return a->distance - b->distance;
    return a->glyph - b->glyph;
}

static void snapshot_sightings(struct display_status *status)
{
    for (int row = 1; row < NUMLINES - 1; ++row) {
        for (int col = 0; col < NUMCOLS; ++col) {
            int glyph = map_glyph(row, col);
            THING *monster = moat(row, col);
            int visible_monster = monster != NULL && (see_monst(monster) || on(player, SEEMONST));
            int enemy = monster_glyph(glyph) && visible_monster;
            if (enemy) {
                if (status->actor_count < sizeof(status->actors) / sizeof(status->actors[0]))
                    status->actors[status->actor_count++] = (struct display_actor){
                        (uintptr_t)monster, row, col, monster->t_oldch
                    };
            }
            // Include anything presented as an item, including a disguised mimic.
            else if (!item_glyph(glyph) || !cansee(row, col) ||
                     (!visible_monster && find_obj(row, col) == NULL))
                continue;
            _Static_assert(NUMLINES * NUMCOLS <= sizeof status->sightings / sizeof status->sightings[0],
                           "Sightings must fit a full map.");
            int dy = abs(row - hero.y), dx = abs(col - hero.x);
            status->sightings[status->sighting_count++] = (struct display_sighting){
                (unsigned char)glyph, (unsigned char)enemy, (unsigned char)(dy > dx ? dy : dx)
            };
        }
    }
    qsort(status->sightings, status->sighting_count, sizeof status->sightings[0], sighting_order);
}

static void snapshot_status(struct display_status *status)
{
    int xp_index = experience_level(pstats.s_exp) - 1;
    *status = (struct display_status) {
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
        .xp_next = e_levels[xp_index],
        .swap_weapon = weapon_swap_slot()
    };
    if (!on(player, ISBLIND)) {
        for (int i = 0; i < 9; ++i) {
            if (lamp_reaches(hero.y + i/3 - 1, hero.x + i%3 - 1))
                status->lamp_tiles |= 1u << i;
        }
    }
    snapshot_inventory(status);
    snapshot_sightings(status);
}

int screen_capture_frame(unsigned char *pixels)
{
    if (!stdscr || !curscr || max_hp <= 0) return 0;
    struct display_status status;
    snapshot_status(&status);
    return display_capture_frame(pixels, stdscr->cells, hero.y, hero.x, &status);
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
        snapshot_status(&status);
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
