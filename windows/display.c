#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>

#include "display.h"
#include "item_icons.h"
#include "../console.h"
#include "../food.h"

#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static HWND window;
static const WCHAR window_class[] = L"RogueCellDisplay";
static const WCHAR instance_mutex[] = L"Local\\Rogue.RogueCellDisplay.Instance";
static const chtype *frame;
static const char *(*describe_tile)(int ch);
static int rows, cols;
static POINT mouse;
static int tracking_mouse;
static int cursor_row, cursor_col, cursor_visible;
static int player_row = -1, player_col = -1;
static struct display_status status;
static int status_visible;
enum { sidebar_columns = 30, inventory_start_row = 10 };
static int sidebar_offset, sidebar_wheel;
static int command_input, direction_input, confirm_item = -1;
static char clicked_item, clicked_hand, clicked_direction;
/* text-screen mouse (see rogue_set_text_mouse in console.h) */
static int text_mouse, text_row = -1, text_col = -1, text_down, text_wheel, text_wheel_acc;
static int highlight_row = -1, highlight_col0, highlight_col1;
static struct volume_slider { int row, col, cells, value; } volume_sliders[4];
static int pointer_x, pointer_cell_width;

void rogue_volume_slider(int id, int row, int col, int cells, int value)
{
    volume_sliders[id] = (struct volume_slider){row, col, cells, value};
}

int rogue_volume_at_pointer(int id)
{
    struct volume_slider s = volume_sliders[id];
    int offset = pointer_x - s.col * pointer_cell_width;
    int span = s.cells * pointer_cell_width - 1;
    if (span <= 0 || text_row != s.row || offset < 0 || offset > span)
        return -1;
    return (offset * 100 + span / 2) / span;
}

static const struct {
    char command;
    const char *verb;
    int confirm;
} item_actions[] = {
    [ITEM_EAT] = {'e', "Eat", 1},
    [ITEM_DRINK] = {'q', "Drink", 1},
    [ITEM_READ] = {'r', "Read", 1},
    [ITEM_WIELD] = {'w', "Wield", 0},
    [ITEM_WEAR] = {'W', "Wear", 0},
    [ITEM_REMOVE_ARMOR] = {'T', "Remove armor", 1},
    [ITEM_PUT_ON] = {'P', "Put on ring", 0},
    [ITEM_REMOVE_RING] = {'R', "Remove ring", 1},
    [ITEM_THROW] = {'t', "Throw", 1},
    [ITEM_ZAP] = {'z', "Zap", 1}
};
enum { animation_timer = 1, animation_frame_ms = 33 };
static int animation_timer_running;
enum { combat_capacity = 24, combat_lifetime_ms = 850 };
static struct combat_popup {
    ULONGLONG started;
    int row, col, incoming;
    enum combat_feedback result;
} combat_popups[combat_capacity];
static size_t combat_next, combat_count;
enum { shot_capacity = 4, shot_point_limit = 128 };
struct shot_point {
    double row, col;
    int visible;
};
static struct shot_path {
    struct shot_point points[shot_point_limit];
    size_t count;
    WCHAR glyph;
    ULONGLONG started;
    int duration;
} recorded_shot, shots[shot_capacity];
static size_t shot_next;
static int pending_key = ERR;
static int text_input;
static const char *(*close_handler)(void);
static int console_visible, console_prompt_active;
enum { console_width = 80, console_height = 24 };
static char console_lines[console_height - 1][console_width];
static int console_col, console_row;
static const char *console_header;
enum { history_capacity = 256 };
static char history[history_capacity][console_width];
static int history_next, history_count, history_top;
static char system_message[512] = "[SYSTEM] ";
static size_t system_length = sizeof("[SYSTEM] ") - 1;
static const char history_title[] =
    " Message history   |   Up/Down, PgUp/PgDn to scroll   |   ` or Esc to return";

static const COLORREF background = RGB(18, 24, 25);
static const COLORREF sidebar_background = RGB(24, 32, 32);
static const COLORREF foreground = RGB(212, 227, 210);
static const COLORREF highlight = RGB(237, 188, 104);
static const COLORREF swap_highlight = RGB(242, 230, 174);
static const COLORREF wielded_highlight = RGB(255, 216, 96);
static const COLORREF enemy_color = RGB(232, 151, 149);

static COLORREF item_color(int glyph, COLORREF fallback)
{
    switch (glyph) {
    case ':': return RGB(181, 231, 159); // Food
    case '!': return RGB(166, 216, 255); // Potion
    case '?': return RGB(239, 218, 166); // Scroll
    case ')': return RGB(218, 224, 235); // Weapon
    case ']': return RGB(179, 192, 223); // Armor
    case '=': return RGB(220, 183, 244); // Ring
    case '/': return RGB(149, 226, 209); // Wand or staff
    case '*': return RGB(249, 207, 103); // Gold
    case ',': return RGB(255, 183, 133); // Amulet
    case '$': return RGB(205, 167, 247); // Detected magic
    default: return fallback;
    }
}
static const COLORREF hover_background = RGB(33, 46, 48);
/* background behind ordinary cells; the paint loop swaps it inside the hover band */
static COLORREF cell_background = RGB(18, 24, 25);

static void append_history(const char *message, size_t remaining)
{
    while (remaining > 0) {
        size_t length = remaining < console_width ? remaining : console_width;
        memset(history[history_next], 0, console_width);
        memcpy(history[history_next], message, length);
        history_next = (history_next + 1) % history_capacity;
        if (history_count < history_capacity)
            ++history_count;
        message += length;
        remaining -= length;
    }
}

static void flush_system_message(void)
{
    size_t prefix_length = sizeof("[SYSTEM] ") - 1;
    if (system_length > prefix_length)
        append_history(system_message, system_length);
    system_length = prefix_length;
}

int rogue_putchar(int ch)
{
    if (ch == '\n' || system_length == sizeof(system_message))
        flush_system_message();
    if (ch != '\n' && ch != '\r')
        system_message[system_length++] = (char)ch;

    if (ch == '\n' || console_col == console_width) {
        if (console_row == console_height - 2) {
            memmove(console_lines, console_lines + 1,
                    sizeof(console_lines) - sizeof(console_lines[0]));
            memset(console_lines[console_row], 0, sizeof(console_lines[0]));
        } else {
            ++console_row;
        }
        console_col = 0;
    }
    if (ch != '\n' && ch != '\r')
        console_lines[console_row][console_col++] = (char)ch;
    return ch;
}

int rogue_printf(const char *format, ...)
{
    char text[512];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (length < 0)
        return length;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        rogue_putchar(*p);
    return length;
}

void rogue_record_message(const char *message)
{
    flush_system_message();
    append_history(message, strlen(message));
}

static int history_last_page(void)
{
    int first = history_count - (rows - 1);
    return first > 0 ? first : 0;
}

static chtype console_cell(int row, int col)
{
    const char *header = console_prompt_active ? console_header : history_title;
    if (row == 0) {
        unsigned char ch = col < (int)strlen(header) ? header[col] : ' ';
        return ch | A_STANDOUT;
    }
    const char *line = NULL;
    if (console_prompt_active && row < console_height)
        line = console_lines[row - 1];
    else if (!console_prompt_active) {
        int index = history_top + row - 1;
        if (index < history_count) {
            int oldest = history_next + history_capacity - history_count;
            line = history[(oldest + index) % history_capacity];
        } else if (row == 1 && history_count == 0) {
            static const char empty[console_width] = " No messages yet.";
            line = empty;
        }
    }
    return line && col < console_width && line[col] ? (unsigned char)line[col] : ' ';
}

static int player_cell_visible(void)
{
    return !console_visible && player_row >= 0 && player_row < rows &&
        player_col >= 0 && player_col < cols &&
        (frame[player_row * cols + player_col] & A_CHARTEXT) == '@';
}

static int is_map_visible(void)
{
    return !console_visible && status_visible;
}

static int shot_active(const struct shot_path *shot, ULONGLONG now)
{
    return shot->count > 1 && now - shot->started < (ULONGLONG)shot->duration;
}

static void update_animation_timer(HWND hwnd)
{
    ULONGLONG now = GetTickCount64();
    size_t last = (combat_next + combat_capacity - 1) % combat_capacity;
    int combat_active = is_map_visible() && combat_count > 0 &&
        now < combat_popups[last].started + combat_lifetime_ms;
    int shots_active = 0;
    if (is_map_visible())
        for (size_t i = 0; i < shot_capacity; ++i)
            shots_active |= shot_active(&shots[i], now);
    int animate = !IsIconic(hwnd) && (player_cell_visible() || combat_active || shots_active);
    if (animate && !animation_timer_running)
        animation_timer_running = SetTimer(hwnd, animation_timer, animation_frame_ms, NULL) != 0;
    else if (!animate && animation_timer_running) {
        KillTimer(hwnd, animation_timer);
        animation_timer_running = 0;
    }
}

void rogue_show_combat(int row, int col, enum combat_feedback result, int incoming)
{
    ULONGLONG now = GetTickCount64();
    ULONGLONG start = now;
    for (size_t i = 0; i < shot_capacity; ++i) {
        const struct shot_path *shot = &shots[i];
        if (!shot_active(shot, now))
            continue;
        const struct shot_point *end = &shot->points[shot->count - 1];
        if (end->visible && end->row == row && end->col == col &&
            start < shot->started + shot->duration)
            start = shot->started + shot->duration;
    }
    combat_popups[combat_next] = (struct combat_popup) {
        start, row, col, incoming, result
    };
    combat_next = (combat_next + 1) % combat_capacity;
    if (combat_count < combat_capacity)
        ++combat_count;
    if (window)
        update_animation_timer(window);
}

void rogue_clear_combat(void)
{
    combat_next = combat_count = 0;
}

void rogue_begin_shot(int glyph)
{
    recorded_shot.count = 0;
    recorded_shot.glyph = (WCHAR)glyph;
}

void rogue_shot_point(double row, double col, int visible)
{
    if (recorded_shot.count < shot_point_limit)
        recorded_shot.points[recorded_shot.count++] = (struct shot_point){row, col, visible};
}

void rogue_end_shot(void)
{
    size_t segment = 1;
    while (segment < recorded_shot.count &&
           !(recorded_shot.points[segment - 1].visible && recorded_shot.points[segment].visible))
        ++segment;
    if (segment >= recorded_shot.count) {
        recorded_shot.count = 0;
        return;
    }

    struct shot_path *shot = &shots[shot_next];
    *shot = recorded_shot;
    recorded_shot.count = 0;
    shot->started = GetTickCount64();
    int duration = (int)(shot->count - 1) * 30;
    shot->duration = duration < 80 ? 80 : duration > 360 ? 360 : duration;
    shot_next = (shot_next + 1) % shot_capacity;

    if (window) {
        update_animation_timer(window);
        InvalidateRect(window, NULL, FALSE);
    }
}

void rogue_clear_shots(void)
{
    for (size_t i = 0; i < shot_capacity; ++i)
        shots[i].count = 0;
    recorded_shot.count = shot_next = 0;
}

static void show_console(HWND hwnd, int visible)
{
    console_visible = visible;
    update_animation_timer(hwnd);
    InvalidateRect(hwnd, NULL, FALSE);
    UpdateWindow(hwnd);
}

static void scroll_history(HWND hwnd, int key)
{
    int top = history_top;
    int last = history_last_page();
    switch (key) {
    case KEY_UP:    --top; break;
    case KEY_DOWN:  ++top; break;
    case KEY_PPAGE: top -= rows - 1; break;
    case KEY_NPAGE: top += rows - 1; break;
    case KEY_HOME:  top = 0; break;
    case KEY_END:   top = last; break;
    default: return;
    }
    if (top < 0)
        top = 0;
    if (top > last)
        top = last;
    if (top != history_top) {
        history_top = top;
        show_console(hwnd, 1);
    }
}

static void draw_cell(HDC dc, RECT bounds, int baseline, chtype cell, int dungeon_tile)
{
    WCHAR glyph = (WCHAR)(cell & A_CHARTEXT);
    int standout_cell = (cell & A_STANDOUT) != 0;
    int enemy = dungeon_tile && glyph >= 'A' && glyph <= 'Z';
    COLORREF item = dungeon_tile ? item_color(glyph, CLR_INVALID) : CLR_INVALID;
    COLORREF text_color = standout_cell ? background : foreground;
    COLORREF fill_color = standout_cell ? highlight : cell_background;
    if (enemy) {
        text_color = enemy_color;
        if (standout_cell)
            fill_color = RGB(78, 41, 43);
    } else if (item != CLR_INVALID) {
        text_color = item;
        if (standout_cell)
            fill_color = RGB(45, 61, 60);
    }
    SetTextColor(dc, text_color);
    SetBkColor(dc, fill_color);
    ExtTextOutW(dc, bounds.left, bounds.top + baseline, ETO_OPAQUE | ETO_CLIPPED,
                &bounds, &glyph, 1, NULL);
}

static void draw_player(HDC dc, RECT bounds, int baseline, chtype cell)
{
    WCHAR glyph = (WCHAR)(cell & A_CHARTEXT);
    int x = bounds.left;
    int y = bounds.top + baseline;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(123, 78, 23));
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            ExtTextOutW(dc, x + dx, y + dy, ETO_CLIPPED, &bounds, &glyph, 1, NULL);
    SetTextColor(dc, RGB(255, 218, 113));
    ExtTextOutW(dc, x, y, ETO_CLIPPED, &bounds, &glyph, 1, NULL);
    SetBkMode(dc, OPAQUE);
}

static void draw_player_particles(HDC dc, RECT cell, RECT dungeon, ULONGLONG now)
{
    // Pixel positions are relative to the cell, so particles scale with the window.
    static const struct { int across, down, delay; } sparks[] = {
        { -11,  -9,   0 }, {  8, 11, 120 }, {  2, -15, 240 }, { -11,  4, 360 },
        {  12,   3, 480 }, { -6, 14, 600 }, {  9, -10, 720 }, {  -3, 15, 840 }
    };
    const int lifetime = 960;
    int width = cell.right - cell.left;
    int height = cell.bottom - cell.top;
    int size = 1 + height / 24;
    int origin_x = cell.left + width / 2;
    int origin_y = cell.top + height / 2;

    for (size_t i = 0; i < sizeof(sparks) / sizeof(sparks[0]); ++i) {
        int age = (int)((now + sparks[i].delay) % lifetime);
        int x = origin_x + width * sparks[i].across * (age + 160) / (8 * lifetime);
        int y = origin_y + height * sparks[i].down * (age + 160) / (16 * lifetime);
        int life = lifetime - age;
        COLORREF color = RGB(18 + 223 * life / lifetime,
                             24 + 153 * life / lifetime,
                             25 +  41 * life / lifetime);
        RECT dot = {x, y, x + size, y + size};
        RECT clipped;
        if (IntersectRect(&clipped, &dot, &dungeon)) {
            SetBkColor(dc, color);
            ExtTextOutW(dc, x, y, ETO_OPAQUE, &clipped, NULL, 0, NULL);
        }
    }
}

static void draw_meter(HDC dc, RECT bounds, int baseline, double progress,
                       COLORREF color, const WCHAR *label)
{
    SetBkColor(dc, RGB(39, 49, 49));
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &bounds, NULL, 0, NULL);

    if (progress > 1.0)
        progress = 1.0;
    if (progress > 0.0) {
        RECT fill = bounds;
        fill.right = fill.left + (int)((fill.right - fill.left) * progress);
        SetBkColor(dc, color);
        ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &fill, NULL, 0, NULL);
    }

    SetTextAlign(dc, TA_CENTER | TA_BASELINE | TA_NOUPDATECP);
    SetTextColor(dc, RGB(245, 245, 237));
    ExtTextOutW(dc, (bounds.left + bounds.right) / 2, baseline, ETO_CLIPPED,
                &bounds, label, (UINT)wcslen(label), NULL);
    SetTextAlign(dc, TA_LEFT | TA_BASELINE | TA_NOUPDATECP);
}

struct grid_layout {
    int left, top, width, height;
};

static int sample_shot(const struct shot_path *shot, ULONGLONG now, double *row, double *col)
{
    if (!shot_active(shot, now))
        return 0;
    double progress = (double)(now - shot->started) * (shot->count - 1) / shot->duration;
    size_t segment = (size_t)progress;
    const struct shot_point *from = &shot->points[segment];
    const struct shot_point *to = from + 1;
    if (!from->visible || !to->visible)
        return 0;
    double fraction = progress - segment;
    *row = from->row + (to->row - from->row) * fraction;
    *col = from->col + (to->col - from->col) * fraction;
    return 1;
}

static void draw_shots(HDC dc, struct grid_layout grid, int baseline)
{
    ULONGLONG now = GetTickCount64();
    RECT dungeon = {grid.left, grid.top + grid.height,
                    grid.left + cols * grid.width, grid.top + (rows - 1) * grid.height};
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(250, 216, 140));
    for (size_t i = 0; i < shot_capacity; ++i) {
        double row, col;
        if (!sample_shot(&shots[i], now, &row, &col))
            continue;
        int x = grid.left + (int)(col * grid.width + 0.5);
        int y = grid.top + (int)(row * grid.height + 0.5) + baseline;
        ExtTextOutW(dc, x, y, ETO_CLIPPED, &dungeon, &shots[i].glyph, 1, NULL);
    }
    SetBkMode(dc, OPAQUE);
}

static RECT sidebar_bounds(struct grid_layout grid)
{
    return (RECT){grid.left - sidebar_columns * grid.width, grid.top,
                  grid.left - grid.width, grid.top + (rows + 1) * grid.height};
}

static int sidebar_row_height(int cell_height)
{
    return cell_height > 1 ? cell_height * 5 / 6 : 1;
}

static int sidebar_visible_rows(int cell_height)
{
    return (rows + 1) * cell_height / sidebar_row_height(cell_height) -
        inventory_start_row - 1;
}

static void scroll_sidebar(int amount, int visible_rows)
{
    int sightings = status.enemies.kinds + status.floor_items.kinds;
    int last = status.item_count + (sightings ? sightings + 2 : 0) - visible_rows;
    sidebar_offset += amount;
    if (sidebar_offset > last)
        sidebar_offset = last;
    if (sidebar_offset < 0)
        sidebar_offset = 0;
}

static void sidebar_text(HDC dc, RECT line, int baseline, COLORREF color, const char *text)
{
    SetTextColor(dc, color);
    ExtTextOutA(dc, line.left, line.top + baseline, ETO_CLIPPED,
                &line, text, (UINT)strlen(text), NULL);
}

static int sidebar_icon_size(RECT row, int column_width)
{
    int size = row.bottom - row.top - 2;
    if (size > 2 * column_width - 2)
        size = 2 * column_width - 2;
    if (size > item_icon_pixels)
        size = item_icon_pixels;
    return size;
}

static void draw_item_icon(HDC dc, RECT row, int column_width, char glyph, COLORREF color)
{
    int size = sidebar_icon_size(row, column_width);
    if (size <= 0)
        return;
    int left = row.left + (2 * column_width - size) / 2;
    int top = row.top + (row.bottom - row.top - size) / 2;
    int r = GetRValue(color), g = GetGValue(color), b = GetBValue(color);
    COLORREF shades[] = {
        RGB(2 * r / 5, 2 * g / 5, 2 * b / 5),
        RGB(2 * r / 3, 2 * g / 3, 2 * b / 3),
        color,
        RGB((3 * r + 255) / 4, (3 * g + 255) / 4, (3 * b + 255) / 4),
        RGB((r + 510) / 3, (g + 510) / 3, (b + 510) / 3)
    };
    // Sample each output pixel at its center to keep the indexed colors sharp.
    int source[item_icon_pixels];
    for (int i = 0; i < size; ++i)
        source[i] = (2 * i + 1) * item_icon_pixels / (2 * size);

    for (size_t i = 0; i < sizeof(inventory_icons) / sizeof(inventory_icons[0]); ++i) {
        if (inventory_icons[i].glyph != glyph)
            continue;
        HBRUSH brush = (HBRUSH)GetStockObject(DC_BRUSH);
        COLORREF old_color = GetDCBrushColor(dc);
        for (int y = 0; y < size; ++y) {
            const char *pixels = inventory_icons[i].pixels[source[y]];
            for (int x = 0; x < size;) {
                char pixel = pixels[source[x]];
                int end = x + 1;
                while (end < size && pixels[source[end]] == pixel)
                    ++end;
                if (pixel != '.') {
                    RECT run = {left + x, top + y, left + end, top + y + 1};
                    SetDCBrushColor(dc, shades[pixel - '1']);
                    FillRect(dc, &run, brush);
                }
                x = end;
            }
        }
        SetDCBrushColor(dc, old_color);
        return;
    }
}

static void draw_armor_badge(HDC dc, RECT row, int column_width, enum armor_comparison comparison)
{
    int size = sidebar_icon_size(row, column_width);
    if (size < 7)
        return;
    int right = row.left + (2 * column_width + size) / 2;
    int top = row.top + (row.bottom - row.top - size) / 2;
    RECT badge = {right - 7, top, right, top + 7};
    int upgrade = comparison == ARMOR_UPGRADE;
    const char *pixels = upgrade ? "..#.." "..#.." "#####" "..#.." "..#.."
                                 : ".###." "....#" "..##." "....." "..#..";
    COLORREF previous = SetBkColor(dc, RGB(24, 32, 32));
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &badge, NULL, 0, NULL);
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 5; ++x)
            if (pixels[y * 5 + x] == '#')
                SetPixelV(dc, badge.left + 1 + x, top + 1 + y,
                          upgrade ? RGB(152, 240, 139) : foreground);
    SetBkColor(dc, previous);
}

static int inventory_at(struct grid_layout grid, POINT point)
{
    if (!command_input || !is_map_visible())
        return -1;
    RECT panel = sidebar_bounds(grid);
    if (!PtInRect(&panel, point))
        return -1;
    int row = (point.y - panel.top) / sidebar_row_height(grid.height) - inventory_start_row;
    if (row < 0 || row >= sidebar_visible_rows(grid.height) ||
        sidebar_offset + row >= status.item_count)
        return -1;
    return sidebar_offset + row;
}

static RECT action_footer(struct grid_layout grid)
{
    RECT footer = sidebar_bounds(grid);
    footer.top = footer.bottom - sidebar_row_height(grid.height);
    footer.left += grid.width;
    footer.right -= grid.width;
    return footer;
}

static void draw_item_action(HDC dc, struct grid_layout grid, int baseline, int hovered)
{
    if (!command_input)
        return;
    RECT footer = action_footer(grid);
    int item = confirm_item >= 0 ? confirm_item : hovered;
    if (item < 0 || item >= status.item_count || status.items[item].action == ITEM_NO_ACTION)
        return;

    char label[32];
    const char *verb = item_actions[status.items[item].action].verb;
    if (confirm_item < 0) {
        snprintf(label, sizeof(label), "Click to %s", verb);
        sidebar_text(dc, footer, baseline, highlight, label);
        return;
    }
    snprintf(label, sizeof(label), "%s %c)?", verb, status.items[item].slot);
    sidebar_text(dc, footer, baseline, highlight, label);
    footer.left = footer.right - 11 * grid.width;
    sidebar_text(dc, footer, baseline, foreground, "[Y]es");
    footer.left = footer.right - 5 * grid.width;
    sidebar_text(dc, footer, baseline, foreground, "[N]o");
}

static void draw_sightings(HDC dc, RECT *line, int baseline, int height, int end,
                           int *position, const struct display_sightings *sightings,
                           COLORREF color, int divider)
{
    int row = *position;
    *position += sightings->kinds;
    for (int glyph = 0; glyph < 128 && row < end; ++glyph) {
        int count = sightings->glyphs[glyph];
        if (!count)
            continue;
        if (row++ < sidebar_offset) {
            divider = 0;
            continue;
        }
        OffsetRect(line, 0, height);
        if (divider) {
            RECT rule = *line;
            rule.bottom = rule.top + 1;
            SetBkColor(dc, RGB(60, 74, 72));
            ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rule, NULL, 0, NULL);
            divider = 0;
        }
        char text[96];
        const char *description = describe_tile ? describe_tile(glyph) : NULL;
        if (!description)
            description = "";
        if (count == 1)
            snprintf(text, sizeof(text), "%c  %s", glyph, description);
        else
            snprintf(text, sizeof(text), "%c  %s x%d", glyph, description, count);
        sidebar_text(dc, *line, baseline, item_color(glyph, color), text);
    }
}

static void draw_sidebar(HDC dc, struct grid_layout grid, const TEXTMETRICW *font)
{
    static const char *const hunger[] = { "Normal", "Hungry", "Weak", "Faint" };
    int hunger_state = status.hunger >= 0 && status.hunger < 4 ? status.hunger : 0;
    WCHAR hp_label[28], xp_label[40];
    char details[96];
    swprintf(hp_label, sizeof(hp_label) / sizeof(*hp_label),
             L"HP %d/%d", status.hp, status.hp_limit);
    int xp_earned = status.xp - status.xp_floor;
    int xp_needed = status.xp_next - status.xp_floor;
    if (xp_needed > 0)
        swprintf(xp_label, sizeof(xp_label) / sizeof(*xp_label),
                 L"XP %d/%d", xp_earned, xp_needed);
    else
        swprintf(xp_label, sizeof(xp_label) / sizeof(*xp_label),
                 L"XP %d MAX", status.xp);
    RECT panel = sidebar_bounds(grid);
    SetBkColor(dc, sidebar_background);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &panel, NULL, 0, NULL);
    double hp_fraction = (double)status.hp / status.hp_limit;

    SetBkMode(dc, TRANSPARENT);
    int height = sidebar_row_height(grid.height);
    int baseline = (height - font->tmHeight) / 2 + font->tmAscent;
    int visible_rows = sidebar_visible_rows(grid.height);
    scroll_sidebar(0, visible_rows);
    RECT line = {panel.left + grid.width, panel.top, panel.right - grid.width,
                 panel.top + height};
    snprintf(details, sizeof(details), "Character [Level %d]", status.level);
    sidebar_text(dc, line, baseline, highlight, details);
    RECT hp = {line.left, line.bottom + 1, line.right, line.bottom + height - 1};
    RECT xp = {hp.left, hp.top + height, hp.right, hp.bottom + height};
    draw_meter(dc, hp, line.bottom + baseline, hp_fraction,
               hp_fraction <= 0.25 ? RGB(142, 51, 48) : RGB(32, 105, 72), hp_label);
    draw_meter(dc, xp, line.bottom + height + baseline,
               xp_needed > 0 ? (double)xp_earned / xp_needed : 1.0,
               RGB(40, 95, 129), xp_label);

    {
        // Food as a bar under XP, out of the stomach's capacity (STOMACHSIZE
        // in rogue.h), with a tick where "Hungry" starts (MORETIME * 2).
        WCHAR food_label[40];
        RECT bar = {xp.left, xp.top + height, xp.right, xp.bottom + height};
        int marker_height = min(4, max(2, height / 5));
        bar.bottom -= marker_height;
        if (hunger_state == 0)
            swprintf(food_label, sizeof(food_label) / sizeof(*food_label),
                     L"Food %d/%d", status.food, STOMACHSIZE);
        else
            swprintf(food_label, sizeof(food_label) / sizeof(*food_label),
                     L"Food %d - %S", status.food, hunger[hunger_state]);
        // green like the food icon, amber when Hungry, red when Weak/Faint
        draw_meter(dc, bar, line.bottom + 2 * height + baseline - marker_height / 2, (double)status.food / STOMACHSIZE,
                   hunger_state >= 2 ? RGB(142, 51, 48) :
                   hunger_state == 1 ? RGB(150, 106, 32) : RGB(104, 140, 80), food_label);
        RECT tick = bar;
        tick.left += (bar.right - bar.left) * (2 * MORETIME) / STOMACHSIZE;
        tick.right = tick.left + 1;
        SetBkColor(dc, RGB(120, 130, 120));
        ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &tick, NULL, 0, NULL);
        int center = bar.left + (bar.right - bar.left) * SAFE_MEAL_LEVEL / STOMACHSIZE;
        HBRUSH brush = (HBRUSH)GetStockObject(DC_BRUSH);
        COLORREF previous = SetDCBrushColor(dc, RGB(176, 245, 151));
        for (int y = 0; y < marker_height; ++y) {
            RECT stripe = {center - y, bar.bottom + y, center + y + 1, bar.bottom + y + 1};
            FillRect(dc, &stripe, brush);
        }
        SetDCBrushColor(dc, previous);
    }

    OffsetRect(&line, 0, 4 * height);
    snprintf(details, sizeof(details), "Dungeon level %d", status.dungeon_level);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, height);
    snprintf(details, sizeof(details), "Strength      %u/%u", status.strength, status.max_strength);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, height);
    snprintf(details, sizeof(details), "Armor class   %d", status.armor);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, height);
    snprintf(details, sizeof(details), "Gold          %d", status.gold);
    sidebar_text(dc, line, baseline, foreground, details);

    OffsetRect(&line, 0, 2 * height);
    int end = sidebar_offset + visible_rows;
    int pack_end = end < status.item_count ? end : status.item_count;
    if (sidebar_offset > 0 && sidebar_offset >= status.item_count)
        details[0] = '\0';
    else if (status.item_count > visible_rows)
        snprintf(details, sizeof(details), "Inventory %d-%d of %d",
                 sidebar_offset + 1, pack_end, status.item_count);
    else
        snprintf(details, sizeof(details), "Inventory (%d)", status.item_count);
    sidebar_text(dc, line, baseline, highlight, details);
    int hovered = tracking_mouse ? inventory_at(grid, mouse) : -1;
    for (int i = sidebar_offset; i < pack_end; ++i) {
        const struct display_item *item = &status.items[i];
        OffsetRect(&line, 0, height);
        const char *prefix = item->equipped == PACK_LEFT_RING ? "Left ring: " :
                             item->equipped == PACK_RIGHT_RING ? "Right ring: " : "";
        int length = snprintf(details, sizeof(details), "%c) %s%s", item->slot, prefix, item->name);
        RECT name = line;
        name.left += 2 * grid.width + grid.width / 2;
        RECT badge = line;
        SIZE badge_size;
        int show_tab = item->slot == status.swap_weapon &&
            GetTextExtentPoint32A(dc, "[Tab]", 5, &badge_size);
        if (show_tab) {
            badge.left = badge.right - badge_size.cx;
            name.right = badge.left - grid.width;
        }
        int text_columns = font->tmAveCharWidth > 0 ?
            (name.right - name.left) / font->tmAveCharWidth : sidebar_columns - 3;
        if (text_columns >= 3 && length > text_columns)
            memcpy(details + text_columns - 3, "...", 4);
        int active = item->equipped != PACK_ITEM;
        int focused = i == confirm_item || (i == hovered && item->action != ITEM_NO_ACTION);
        COLORREF icon_color = item_color(item->glyph, foreground);
        COLORREF color = item->equipped == PACK_WEAPON ? wielded_highlight :
            show_tab ? swap_highlight :
            item_color(item->glyph, active ? highlight : foreground);
        if (active || focused) {
            COLORREF fill = focused ? RGB(46, 56, 51) : sidebar_background;
            if (active) {
                // Mix in a quarter of the item color to keep the text legible.
                fill = RGB((3 * GetRValue(fill) + GetRValue(color)) / 4,
                           (3 * GetGValue(fill) + GetGValue(color)) / 4,
                           (3 * GetBValue(fill) + GetBValue(color)) / 4);
            }
            COLORREF previous = SetBkColor(dc, fill);
            ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &line, NULL, 0, NULL);
            SetBkColor(dc, previous);
        }
        draw_item_icon(dc, line, grid.width, item->glyph, icon_color);
        if (item->armor_comparison != ARMOR_UNMARKED)
            draw_armor_badge(dc, line, grid.width, item->armor_comparison);
        sidebar_text(dc, name, baseline, color, details);
        if (show_tab)
            sidebar_text(dc, badge, baseline, swap_highlight, "[Tab]");
    }
    if (status.enemies.kinds || status.floor_items.kinds) {
        int position = status.item_count;
        if (position >= sidebar_offset && position < end)
            OffsetRect(&line, 0, height);
        if (++position >= sidebar_offset && position < end) {
            OffsetRect(&line, 0, height);
            sidebar_text(dc, line, baseline, highlight, "Seen");
        }
        ++position;
        draw_sightings(dc, &line, baseline, height, end, &position,
                       &status.enemies, enemy_color, 0);
        draw_sightings(dc, &line, baseline, height, end, &position,
                       &status.floor_items, foreground, status.enemies.kinds != 0);
    }
    draw_item_action(dc, grid, baseline, hovered);
    SetBkMode(dc, OPAQUE);
}

static COLORREF combat_color(const struct combat_popup *popup, int strength)
{
    COLORREF color = popup->result == COMBAT_MISS ? RGB(178, 183, 191) :
        popup->incoming ? RGB(255, 116, 109) :
        popup->result == COMBAT_EXCELLENT ? RGB(255, 221, 90) : RGB(245, 245, 237);
    return RGB(18 + (GetRValue(color) - 18) * strength / 255,
               24 + (GetGValue(color) - 24) * strength / 255,
               25 + (GetBValue(color) - 25) * strength / 255);
}

static int place_combat_label(RECT *bounds, RECT dungeon, const RECT *placed,
                              size_t count, int direction, int horizontal_step)
{
    static const int positions[][2] = {
        {0, 0}, {0, 1}, {-1, 0}, {1, 0}, {0, 2},
        {-1, 1}, {1, 1}, {-2, 0}, {2, 0}, {-1, 2}, {1, 2}
    };
    int height = bounds->bottom - bounds->top;
    for (size_t i = 0; i < sizeof(positions) / sizeof(positions[0]); ++i) {
        RECT candidate = *bounds;
        OffsetRect(&candidate, positions[i][0] * horizontal_step,
                   positions[i][1] * height * direction);
        if (candidate.left < dungeon.left)
            OffsetRect(&candidate, dungeon.left - candidate.left, 0);
        if (candidate.right > dungeon.right)
            OffsetRect(&candidate, dungeon.right - candidate.right, 0);
        if (candidate.top < dungeon.top)
            OffsetRect(&candidate, 0, dungeon.top - candidate.top);
        if (candidate.bottom > dungeon.bottom)
            OffsetRect(&candidate, 0, dungeon.bottom - candidate.bottom);

        size_t overlap = 0;
        RECT intersection;
        while (overlap < count &&
               !IntersectRect(&intersection, &candidate, &placed[overlap]))
            ++overlap;
        if (overlap == count) {
            *bounds = candidate;
            return 1;
        }
    }
    return 0;
}

static void draw_combat(HDC dc, struct grid_layout grid, const TEXTMETRICW *font)
{
    ULONGLONG now = GetTickCount64();
    RECT dungeon = {grid.left, grid.top + grid.height,
                    grid.left + cols * grid.width, grid.top + (rows - 1) * grid.height};
    RECT placed[combat_capacity];
    size_t placed_count = 0;
    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_CENTER | TA_BASELINE | TA_NOUPDATECP);
    for (size_t i = 0; i < combat_count; ++i) {
        size_t index = (combat_next + combat_capacity - combat_count + i) % combat_capacity;
        const struct combat_popup *popup = &combat_popups[index];
        if (now < popup->started || now - popup->started >= combat_lifetime_ms ||
            popup->row <= 0 || popup->row >= rows - 1 ||
            popup->col < 0 || popup->col >= cols)
            continue;

        int age = (int)(now - popup->started);
        const WCHAR *label = popup->result == COMBAT_EXCELLENT ? L"Excellent hit" :
            popup->result == COMBAT_MISS ? L"Miss" : L"Hit";
        int length = (int)wcslen(label);
        SIZE extent;
        if (!GetTextExtentPoint32W(dc, label, length, &extent))
            continue;
        int tile_top = grid.top + popup->row * grid.height;
        int x = grid.left + popup->col * grid.width + grid.width / 2;
        int label_height = font->tmHeight + 2;
        int direction = popup->incoming ? 1 : -1;
        int top = popup->incoming ? tile_top + grid.height + 2 : tile_top - label_height - 2;
        int half_width = (extent.cx + 5) / 2;
        if (top < dungeon.top || top + label_height > dungeon.bottom) {
            int side = half_width + grid.width / 2 + 2;
            x += x - side - half_width < dungeon.left ? side : -side;
            top = tile_top + (grid.height - label_height) / 2;
        }
        top += direction * age * grid.height / combat_lifetime_ms;
        RECT bounds = {x - half_width, top, x + half_width, top + label_height};
        if (!place_combat_label(&bounds, dungeon, placed, placed_count, direction, 2 * grid.width))
            continue;
        placed[placed_count++] = bounds;
        x = (bounds.left + bounds.right) / 2;
        int y = bounds.top + 1 + font->tmAscent;
        int strength = (combat_lifetime_ms - age) * 255 / 340;
        if (strength > 255)
            strength = 255;
        SetTextColor(dc, background);
        ExtTextOutW(dc, x + 1, y + 1, ETO_CLIPPED, &dungeon, label, length, NULL);
        SetTextColor(dc, combat_color(popup, strength));
        ExtTextOutW(dc, x, y, ETO_CLIPPED, &dungeon, label, length, NULL);
    }
    SetTextAlign(dc, TA_LEFT | TA_BASELINE | TA_NOUPDATECP);
    SetBkMode(dc, OPAQUE);
}

static struct grid_layout grid_layout(RECT client)
{
    int width = client.right / (cols + sidebar_columns);
    int height = client.bottom / (rows + 1);
    int sidebar = is_map_visible() ? sidebar_columns * width : 0;
    return (struct grid_layout) {
        (client.right - cols * width + sidebar) / 2,
        (client.bottom - (rows + 1) * height) / 2,
        width, height
    };
}

static void execute_inventory_click(int index)
{
    const struct display_item *item = &status.items[index];
    enum item_action action = item->action;
    confirm_item = -1;
    if (action == ITEM_REMOVE_RING)
        clicked_hand = item->equipped == PACK_LEFT_RING ? 'l' : 'r';
    else if (action != ITEM_REMOVE_ARMOR)
        clicked_item = item->slot;
    pending_key = item_actions[action].command;
}

static void click_inventory(HWND hwnd, POINT point)
{
    if (!command_input || !is_map_visible())
        return;
    RECT client;
    GetClientRect(hwnd, &client);
    struct grid_layout grid = grid_layout(client);
    RECT footer = action_footer(grid);
    if (confirm_item >= 0 && PtInRect(&footer, point)) {
        if (point.x >= footer.right - 11 * grid.width &&
            point.x < footer.right - 5 * grid.width)
            execute_inventory_click(confirm_item);
        else if (point.x >= footer.right - 5 * grid.width)
            confirm_item = -1;
    } else {
        int index = inventory_at(grid, point);
        if (index < 0 || status.items[index].action == ITEM_NO_ACTION)
            confirm_item = -1;
        else if (item_actions[status.items[index].action].confirm)
            confirm_item = index;
        else
            execute_inventory_click(index);
    }
    InvalidateRect(hwnd, NULL, FALSE);
}

/* Text-screen mouse: is it on, and is a text screen (not the map) showing? */
static int text_mouse_active(void)
{
    return text_mouse && !is_map_visible();
}

/* Wake whoever is waiting for a key, without dropping a real keystroke. */
static void post_text_mouse(void)
{
    if (pending_key == ERR)
        pending_key = ROGUE_MOUSE_KEY;
}

/* Track the text cell under the mouse; returns 1 if it changed. */
static int update_text_cell(HWND hwnd, POINT point)
{
    RECT client;
    GetClientRect(hwnd, &client);
    struct grid_layout grid = grid_layout(client);
    int x = point.x - grid.left, y = point.y - grid.top;
    int row = -1, col = -1;
    if (grid.width > 0 && grid.height > 0 && x >= 0 && y >= 0 &&
        x < cols * grid.width && y < rows * grid.height) {
        row = y / grid.height;
        col = x / grid.width;
    }
    int moved = x != pointer_x || pointer_cell_width != grid.width;
    pointer_x = x;
    pointer_cell_width = grid.width;
    if (row == text_row && col == text_col && !moved)
        return 0;
    text_row = row;
    text_col = col;
    return 1;
}

void rogue_set_text_mouse(int enabled)
{
    text_mouse = enabled != 0;
    if (!enabled)
        memset(volume_sliders, 0, sizeof volume_sliders);
    if (text_down && window)
        ReleaseCapture();
    text_row = text_col = -1;
    text_down = text_wheel = text_wheel_acc = 0;
    highlight_row = -1;
    if (pending_key == ROGUE_MOUSE_KEY)
        pending_key = ERR;
}

void rogue_text_highlight(int row, int col0, int col1)
{
    if (row == highlight_row && (row < 0 || (col0 == highlight_col0 && col1 == highlight_col1)))
        return;
    highlight_row = row;
    highlight_col0 = col0;
    highlight_col1 = col1;
    if (window)
        InvalidateRect(window, NULL, FALSE);
}

void rogue_text_mouse(int *row, int *col, int *down, int *wheel)
{
    *row = text_row;
    *col = text_col;
    *down = text_down;
    *wheel = text_wheel;
    text_wheel = 0;
}

static int mouse_tile(struct grid_layout grid, POINT point)
{
    int x = point.x - grid.left;
    int y = point.y - grid.top;
    if (x < 0 || x >= cols * grid.width ||
        y < grid.height || y >= (rows - 1) * grid.height)
        return -1;
    return (y / grid.height) * cols + x / grid.width;
}

static void click_dungeon(HWND hwnd, POINT point)
{
    if (!is_map_visible() || (!command_input && !direction_input))
        return;
    RECT client;
    GetClientRect(hwnd, &client);
    int index = mouse_tile(grid_layout(client), point);
    if (index < 0)
        return;

    int row = index / cols, col = index % cols;
    if (direction_input) {
        char direction = screen_map_direction(row, col);
        if (direction)
            pending_key = direction;
    } else {
        struct display_map_action action = screen_map_action(row, col);
        if (action.command) {
            clicked_direction = action.direction;
            clicked_item = action.item;
            pending_key = action.command;
        }
    }
}

static void draw_mouse_look(HDC dc, struct grid_layout grid, int baseline)
{
    if (!tracking_mouse || !describe_tile)
        return;
    int index = mouse_tile(grid, mouse);
    if (index < 0)
        return;

    int glyph = frame[index] & A_CHARTEXT;
    const char *description = glyph == ' ' ? "no visible detail" : describe_tile(glyph);
    if (!description)
        return;

    int tile_x = grid.left + (index % cols) * grid.width;
    int tile_y = grid.top + (index / cols) * grid.height;
    RECT tile = {tile_x, tile_y, tile_x + grid.width, tile_y + grid.height};
    SetDCBrushColor(dc, RGB(107, 129, 116));
    FrameRect(dc, &tile, (HBRUSH)GetStockObject(DC_BRUSH));

    int row = index / cols, col = index % cols;
    const char *action = direction_input ?
        (screen_map_direction(row, col) ? "Aim" : NULL) :
        command_input ? screen_map_action(row, col).hint : NULL;
    char label[100];
    int length = snprintf(label, sizeof(label), "Look: %s%s%s", description,
                          action ? "  |  Click: " : "", action ? action : "");
    if (length < 0)
        return;
    if (length >= (int)sizeof(label))
        length = (int)sizeof(label) - 1;
    int top = grid.top + rows * grid.height;
    RECT bounds = {grid.left, top, grid.left + cols * grid.width, top + grid.height};
    SetTextColor(dc, glyph >= 'A' && glyph <= 'Z' ? enemy_color : item_color(glyph, foreground));
    SetBkColor(dc, background);
    ExtTextOutA(dc, grid.left, top + baseline, ETO_OPAQUE | ETO_CLIPPED,
                &bounds, label, (UINT)length, NULL);
}

static void paint(HWND hwnd)
{
    PAINTSTRUCT paint_info;
    RECT client;
    HDC target = BeginPaint(hwnd, &paint_info);
    GetClientRect(hwnd, &client);
    if (client.right <= 0 || client.bottom <= 0) {
        EndPaint(hwnd, &paint_info);
        return;
    }

    HDC buffer = CreateCompatibleDC(target);
    HBITMAP bitmap = buffer ?
        CreateCompatibleBitmap(target, client.right, client.bottom) : NULL;
    HGDIOBJ old_bitmap = bitmap ? SelectObject(buffer, bitmap) : NULL;
    HDC dc = old_bitmap ? buffer : target;
    struct grid_layout grid = grid_layout(client);
    int width = grid.width, height = grid.height;
    int left = grid.left, top = grid.top;
    HBRUSH brush = CreateSolidBrush(background);
    FillRect(dc, &client, brush);
    DeleteObject(brush);

    // A positive GDI height includes the font's internal leading.
    HFONT font = CreateFontW(height - 4, width, 0, 0, FW_NORMAL, FALSE, FALSE,
                            FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            FIXED_PITCH | FF_MODERN, L"Consolas");
    HGDIOBJ old_font = font ? SelectObject(dc, font) : NULL;
    TEXTMETRICW metrics = {0};
    GetTextMetricsW(dc, &metrics);
    int baseline = (height - metrics.tmHeight) / 2 + metrics.tmAscent;
    UINT old_alignment = SetTextAlign(dc, TA_LEFT | TA_BASELINE | TA_NOUPDATECP);
    int show_player = player_cell_visible();
    int show_status = !console_visible && status_visible;
    int text_rows = rows - show_status;
    int band = text_mouse_active() && highlight_row >= 0 && highlight_row < text_rows;
    if (band) {                         /* hovered line on a text screen */
        RECT strip = { left + highlight_col0 * width - width / 2, top + highlight_row * height,
                       left + (highlight_col1 + 1) * width + width / 2,
                       top + (highlight_row + 1) * height };
        HBRUSH hover = CreateSolidBrush(hover_background);
        FillRect(dc, &strip, hover);
        DeleteObject(hover);
    }
    for (int row = 0; row < text_rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            chtype cell = console_visible ? console_cell(row, col) : frame[row * cols + col];
            RECT bounds = { left + col * width, top + row * height,
                            left + (col + 1) * width, top + (row + 1) * height };
            int is_player = show_player && row == player_row && col == player_col;
            cell_background = band && row == highlight_row &&
                              col >= highlight_col0 && col <= highlight_col1 ?
                              hover_background : background;
            if (!is_player && cell != ' ')
                draw_cell(dc, bounds, baseline, cell, show_status && row > 0);
            if (!console_visible && !is_player && cursor_visible &&
                cursor_row == row && cursor_col == col) {
                bounds.top = bounds.bottom - 2;
                HBRUSH cursor = CreateSolidBrush(highlight);
                FillRect(dc, &bounds, cursor);
                DeleteObject(cursor);
            }
        }
    }
    cell_background = background;
    if (!console_visible && text_mouse_active()) {
        HBRUSH brush = (HBRUSH)GetStockObject(DC_BRUSH);
        for (int i = 0; i < 4; ++i) {
            struct volume_slider s = volume_sliders[i];
            if (!s.cells)
                continue;
            int x = left + s.col * width;
            int y = top + s.row * height + height / 2;
            int span = s.cells * width;
            int thumb = x + (span - 1) * s.value / 100;
            int thickness = max(2, height / 7);
            RECT track = {x, y - thickness / 2, x + span, y + (thickness + 1) / 2};
            SetDCBrushColor(dc, RGB(66, 78, 79));
            FillRect(dc, &track, brush);
            track.right = thumb + 1;
            SetDCBrushColor(dc, RGB(112, 180, 156));
            FillRect(dc, &track, brush);
            RECT knob = {thumb - 2, y - height / 4, thumb + 3, y + height / 4 + 1};
            SetDCBrushColor(dc, RGB(202, 236, 216));
            FillRect(dc, &knob, brush);
        }
    }
    if (show_status)
        draw_shots(dc, grid, baseline);
    if (show_player) {
        RECT bounds = {left + player_col * width, top + player_row * height,
                       left + (player_col + 1) * width, top + (player_row + 1) * height};
        RECT dungeon = {left, top + height, left + cols * width, top + (rows - 1) * height};
        draw_player_particles(dc, bounds, dungeon, GetTickCount64());
        draw_player(dc, bounds, baseline, frame[player_row * cols + player_col]);
    }
    if (show_status)
        draw_mouse_look(dc, grid, baseline);
    if (show_status) {
        HFONT compact = CreateFontW(height * 2 / 3, (width * 4 + 2) / 5, 0, 0,
                                   FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
        HGDIOBJ previous = compact ? SelectObject(dc, compact) : NULL;
        TEXTMETRICW compact_metrics = metrics;
        GetTextMetricsW(dc, &compact_metrics);
        draw_sidebar(dc, grid, &compact_metrics);
        if (combat_count > 0)
            draw_combat(dc, grid, &compact_metrics);
        if (previous)
            SelectObject(dc, previous);
        if (compact)
            DeleteObject(compact);
    }
    SetTextAlign(dc, old_alignment);
    if (old_font)
        SelectObject(dc, old_font);
    if (font)
        DeleteObject(font);
    if (old_bitmap) {
        BitBlt(target, 0, 0, client.right, client.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, old_bitmap);
    }
    if (bitmap)
        DeleteObject(bitmap);
    if (buffer)
        DeleteDC(buffer);
    EndPaint(hwnd, &paint_info);
}

static int movement_key(WPARAM key)
{
    if (key >= VK_NUMPAD1 && key <= VK_NUMPAD9) {
        static const int keypad[] = {
            KEY_END, KEY_DOWN, KEY_NPAGE, KEY_LEFT, '.', KEY_RIGHT, KEY_HOME, KEY_UP, KEY_PPAGE
        };
        return text_input && !console_visible ? ERR : keypad[key - VK_NUMPAD1];
    }
    switch (key) {
    case VK_LEFT: return KEY_LEFT;
    case VK_RIGHT: return KEY_RIGHT;
    case VK_UP: return KEY_UP;
    case VK_DOWN: return KEY_DOWN;
    case VK_HOME: return KEY_HOME;
    case VK_END: return KEY_END;
    case VK_PRIOR: return KEY_PPAGE;
    case VK_NEXT: return KEY_NPAGE;
    case VK_CLEAR: return '.';
    default: return ERR;
    }
}

static int movement_command(int direction, int stop_at_junction)
{
    int key;
    switch (direction) {
    case KEY_LEFT:  key = 'h'; break;
    case KEY_RIGHT: key = 'l'; break;
    case KEY_UP:    key = 'k'; break;
    case KEY_DOWN:  key = 'j'; break;
    case KEY_HOME:  key = 'y'; break;
    case KEY_END:   key = 'b'; break;
    case KEY_PPAGE: key = 'u'; break;
    case KEY_NPAGE: key = 'n'; break;
    default: return direction;
    }
    return stop_at_junction ? key & 0x1f : key;
}

static int shifted_direction(WPARAM key, LPARAM data)
{
    if (GetKeyState(VK_SHIFT) < 0)
        return 1;
    // With Num Lock on, Shift can turn a keypad digit into a non-extended navigation key.
    return !(key >= VK_NUMPAD1 && key <= VK_NUMPAD9) &&
        (data & 0x00ff0000L) && !(data & 0x01000000L) && (GetKeyState(VK_NUMLOCK) & 1);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM key, LPARAM data)
{
    switch (message) {
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_TIMER:
        if (key == animation_timer && animation_timer_running) {
            InvalidateRect(hwnd, NULL, FALSE);
            update_animation_timer(hwnd);
        }
        return 0;
    case WM_SIZE:
        update_animation_timer(hwnd);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *limits = (MINMAXINFO *)data;
        RECT minimum = {0, 0, (cols + sidebar_columns) * 7, (rows + 1) * 13};
        AdjustWindowRect(&minimum, WS_OVERLAPPEDWINDOW, FALSE);
        limits->ptMinTrackSize.x = minimum.right - minimum.left;
        limits->ptMinTrackSize.y = minimum.bottom - minimum.top;
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT point = {GET_X_LPARAM(data), GET_Y_LPARAM(data)};
        RECT client;
        GetClientRect(hwnd, &client);
        struct grid_layout grid = grid_layout(client);
        int previous = tracking_mouse ? mouse_tile(grid, mouse) : -1;
        int previous_item = tracking_mouse ? inventory_at(grid, mouse) : -1;
        if (!tracking_mouse) {
            TRACKMOUSEEVENT tracking = {sizeof(tracking), TME_LEAVE, hwnd, 0};
            tracking_mouse = TrackMouseEvent(&tracking) != 0;
        }
        mouse = point;
        if (text_mouse_active() && update_text_cell(hwnd, point))
            post_text_mouse();
        if (is_map_visible() && (mouse_tile(grid, mouse) != previous ||
                                 inventory_at(grid, mouse) != previous_item))
            InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        POINT point = {GET_X_LPARAM(data), GET_Y_LPARAM(data)};
        if (text_mouse_active() || text_down) {
            update_text_cell(hwnd, point);
            if (text_down)
                ReleaseCapture();
            text_down = 0;
            post_text_mouse();
            return 0;
        }
        if (confirm_item < 0)
            click_dungeon(hwnd, point);
        if (pending_key == ERR)
            click_inventory(hwnd, point);
        return 0;
    }
    }
    case WM_LBUTTONDOWN:
        if (text_mouse_active()) {
            POINT point = {GET_X_LPARAM(data), GET_Y_LPARAM(data)};
            update_text_cell(hwnd, point);
            text_down = 1;
            SetCapture(hwnd);           /* keep dragging off the window */
            post_text_mouse();
            return 0;
        }
        break;
    case WM_MOUSELEAVE:
        tracking_mouse = 0;
        if (text_mouse_active() && !text_down && text_row >= 0) {
            text_row = text_col = -1;
            post_text_mouse();
        }
        if (status_visible && !console_visible)
            InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        if (text_mouse_active()) {
            text_wheel_acc += GET_WHEEL_DELTA_WPARAM(key);
            int notches = text_wheel_acc / WHEEL_DELTA;
            text_wheel_acc %= WHEEL_DELTA;
            if (notches) {
                text_wheel += notches;
                post_text_mouse();
            }
            return 0;
        }
        if (!is_map_visible())
            break;
        POINT point = {GET_X_LPARAM(data), GET_Y_LPARAM(data)};
        RECT client;
        ScreenToClient(hwnd, &point);
        GetClientRect(hwnd, &client);
        struct grid_layout grid = grid_layout(client);
        RECT panel = sidebar_bounds(grid);
        if (PtInRect(&panel, point)) {
            sidebar_wheel += GET_WHEEL_DELTA_WPARAM(key);
            int steps = sidebar_wheel / WHEEL_DELTA;
            sidebar_wheel %= WHEEL_DELTA;
            if (steps)
                confirm_item = -1;
            scroll_sidebar(-3 * steps, sidebar_visible_rows(grid.height));
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN: {
        int direction = movement_key(key);
        if (console_visible && !console_prompt_active)
            scroll_history(hwnd, direction);
        else if (!console_visible && direction != ERR) {
            confirm_item = -1;
            pending_key = movement_command(direction, command_input && shifted_direction(key, data));
        }
        return 0;
    }
    case WM_CHAR:
        if (confirm_item >= 0) {
            if (key == 'y' || key == 'Y') {
                execute_inventory_click(confirm_item);
                return 0;
            }
            confirm_item = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            if (key == 'n' || key == 'N' || key == 27)
                return 0;
        }
        if (key == '\t' && command_input && is_map_visible()) {
            if (status.swap_weapon && !(data & (1L << 30))) {
                clicked_item = status.swap_weapon;
                pending_key = 'w';
            }
            return 0;
        }
        if (key == '`') {
            if (!console_prompt_active && !(data & (1L << 30))) {
                if (!console_visible) {
                    flush_system_message();
                    history_top = history_last_page();
                }
                show_console(hwnd, !console_visible);
            }
            return 0;
        }
        if (console_visible && !console_prompt_active) {
            if (key == 27)
                show_console(hwnd, 0);
            return 0;
        }
        if (key > 0 && key <= 255)
            pending_key = (int)key;
        return 0;
    case WM_CLOSE: {
        if (console_prompt_active) {
            pending_key = '\r';
            return 0;
        }
        if (!close_handler)
            exit(EXIT_SUCCESS);
        const char *error = close_handler();
        if (error == NULL)
            exit(EXIT_SUCCESS);
        MessageBoxA(hwnd, error, "Rogue could not save", MB_OK | MB_ICONERROR);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, key, data);
}

void rogue_set_close_handler(const char *(*handler)(void))
{
    close_handler = handler;
}

void rogue_set_text_input(int enabled)
{
    text_input = enabled;
}

void rogue_set_command_input(int enabled)
{
    command_input = enabled;
    confirm_item = -1;
    if (window && tracking_mouse)
        InvalidateRect(window, NULL, FALSE);
}

int rogue_take_clicked_item(void)
{
    int slot = clicked_item;
    clicked_item = 0;
    return slot;
}

int rogue_take_clicked_hand(void)
{
    int hand = clicked_hand;
    clicked_hand = 0;
    return hand;
}

void rogue_set_direction_input(int enabled)
{
    direction_input = enabled;
    if (window && tracking_mouse)
        InvalidateRect(window, NULL, FALSE);
}

int rogue_take_clicked_direction(void)
{
    int direction = clicked_direction;
    clicked_direction = 0;
    return direction;
}

void display_open(int row_count, int col_count, const chtype *cells,
                  const char *(*describe)(int ch))
{
    if (window)
        return;
    rows = row_count;
    cols = col_count;
    frame = cells;
    describe_tile = describe;
    tracking_mouse = 0;
    pending_key = ERR;
    console_visible = 0;
    status_visible = 0;
    sidebar_offset = sidebar_wheel = 0;
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW type = {0};
    type.style = CS_HREDRAW | CS_VREDRAW;
    type.lpfnWndProc = window_proc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    type.lpszClassName = window_class;
    RegisterClassW(&type);

    RECT size = {0, 0, (cols + sidebar_columns) * 10, (rows + 1) * 24};
    AdjustWindowRect(&size, WS_OVERLAPPEDWINDOW, FALSE);
    window = CreateWindowW(type.lpszClassName, L"Rogue", WS_OVERLAPPEDWINDOW,
                           CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left,
                           size.bottom - size.top, NULL, NULL, instance, NULL);
    if (window == NULL) {
        fputs("Could not open the Rogue window.\n", stderr);
        exit(EXIT_FAILURE);
    }
    ShowWindow(window, SW_SHOWNORMAL);
}

void display_present(int row, int col, int show_cursor, int hero_row, int hero_col,
                     const struct display_status *hud)
{
    cursor_row = row;
    cursor_col = col;
    cursor_visible = show_cursor;
    player_row = hero_row;
    player_col = hero_col;
    status_visible = hud != NULL;
    if (status_visible)
        status = *hud;
    update_animation_timer(window);
    InvalidateRect(window, NULL, FALSE);
    UpdateWindow(window);
}

void display_close(void)
{
    if (window) {
        if (animation_timer_running)
            KillTimer(window, animation_timer);
        animation_timer_running = 0;
        rogue_clear_combat();
        rogue_clear_shots();
        player_row = player_col = -1;
        DestroyWindow(window);
        window = NULL;
    }
}

int display_key(int timeout_ms)
{
    DWORD start = GetTickCount();
    while (pending_key == ERR) {
        MSG message;
        if (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT)
                exit(EXIT_SUCCESS);
            // Handled keypad digits must not also produce an input character.
            if (message.message != WM_KEYDOWN || movement_key(message.wParam) == ERR)
                TranslateMessage(&message);
            int was_visible = console_visible;
            DispatchMessageW(&message);
            if (was_visible != console_visible)
                start = GetTickCount();
        } else {
            DWORD elapsed = GetTickCount() - start;
            int timed = timeout_ms && !console_visible;
            if (timed && elapsed >= (DWORD)timeout_ms)
                return ERR;
            DWORD wait = timed ? (DWORD)timeout_ms - elapsed : INFINITE;
            if (MsgWaitForMultipleObjects(0, NULL, FALSE, wait, QS_ALLINPUT) != WAIT_OBJECT_0)
                return ERR;
        }
    }
    int key = pending_key;
    pending_key = ERR;
    return key;
}

void display_flush_keys(void)
{
    MSG message;
    pending_key = ERR;
    while (PeekMessageW(&message, window, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE))
        ;
}

int rogue_console_prompt(const char *prompt)
{
    static const chtype empty_frame[console_width * console_height] = {0};
    int temporary = window == NULL;
    if (temporary)
        display_open(console_height, console_width, empty_frame, NULL);
    int was_visible = console_visible;
    console_header = prompt;
    console_prompt_active = 1;
    show_console(window, 1);
    int key = display_key(0);
    console_prompt_active = 0;
    console_header = NULL;
    if (temporary)
        display_close();
    else
        show_console(window, was_visible);
    return key;
}

extern int main(int argc, char **argv, char **envp);

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show)
{
    (void)instance;
    (void)previous;
    (void)command;
    (void)show;
    HANDLE guard = CreateMutexW(NULL, FALSE, instance_mutex);
    if (!guard) {
        MessageBoxW(NULL, L"Could not check whether Rogue is already running.",
                    L"Rogue", MB_OK | MB_ICONERROR);
        return EXIT_FAILURE;
    }

    int already_running = GetLastError() == ERROR_ALREADY_EXISTS;
    HWND existing = FindWindowW(window_class, NULL);
    if (already_running || existing) {
        if (existing) {
            if (IsIconic(existing))
                ShowWindowAsync(existing, SW_RESTORE);
            if (!SetForegroundWindow(existing))
                FlashWindow(existing, TRUE);
        } else {
            MessageBoxW(NULL, L"Rogue is already running.", L"Rogue", MB_OK | MB_ICONINFORMATION);
        }
        CloseHandle(guard);
        return EXIT_SUCCESS;
    }

    int result = main(__argc, __argv, _environ);
    CloseHandle(guard);
    return result;
}
