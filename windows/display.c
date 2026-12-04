#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>

#include "display.h"
#ifdef ROGUE_SOUND
#include "sound.h"
#endif
#include "mode_picker.h"
#include "checkpoint.h"
#include "render_internal.h"

#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static struct render_view view = {.player_row = -1, .player_col = -1, .confirm_item = -1};
const struct render_view *const current_view = &view;
static HWND window;
HWND mode_picker_window(void) { return window; }
static const WCHAR window_class[] = L"RogueCellDisplay";
static const WCHAR instance_mutex[] = L"Local\\Rogue.RogueCellDisplay.Instance";
static int cursor_row, cursor_col, cursor_visible;

static int sidebar_wheel;
static int direction_input, command_input;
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

enum { animation_timer = 1, animation_frame_ms = 16 };
static int animation_timer_running;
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

const COLORREF background = RGB(18, 24, 25);
const COLORREF foreground = RGB(212, 227, 210);
const COLORREF highlight = RGB(237, 188, 104);
const COLORREF enemy_color = RGB(232, 151, 149);

COLORREF item_color(int glyph, COLORREF fallback)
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
    int first = history_count - (view.rows - 1);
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

int player_cell_visible(void)
{
    return !console_visible && view.player_row >= 0 && view.player_row < view.rows &&
        view.player_col >= 0 && view.player_col < view.cols &&
        (view.frame[view.player_row * view.cols + view.player_col] & A_CHARTEXT) == '@';
}

int is_map_visible(void)
{
    return !console_visible && view.status_visible;
}

static void update_animation_timer(HWND hwnd)
{
    ULONGLONG now = GetTickCount64();
    int animate = !IsIconic(hwnd) && (player_cell_visible() || effects_active(now));
    if (animate && !animation_timer_running)
        animation_timer_running = SetTimer(hwnd, animation_timer, animation_frame_ms, NULL) != 0;
    else if (!animate && animation_timer_running) {
        KillTimer(hwnd, animation_timer);
        animation_timer_running = 0;
    }
}

void animation_changed(void)
{
    if (window) {
        update_animation_timer(window);
        InvalidateRect(window, NULL, FALSE);
    }
}

static void refresh_hover(HWND hwnd);

static void show_console(HWND hwnd, int visible)
{
    console_visible = visible;
    refresh_hover(hwnd);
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
    case KEY_PPAGE: top -= view.rows - 1; break;
    case KEY_NPAGE: top += view.rows - 1; break;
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

/* Rogue stores all four corners as '-'. Turn at the end of a visible
 * horizontal run when a vertical wall or doorway continues above or below. */
void draw_room_wall(HDC dc, RECT bounds, int glyph, int north, int south, int west, int east, COLORREF color)
{
    int cx = (bounds.left + bounds.right) / 2;
    int cy = (bounds.top + bounds.bottom) / 2;
    int weight = max(1, min(bounds.right - bounds.left, bounds.bottom - bounds.top) / 7);
    int x = cx - weight / 2, y = cy - weight / 2;
    int left = west == '-' || west == '+', right = east == '-' || east == '+';
    int up = north == '|' || north == '+', down = south == '|' || south == '+';
    int corner = glyph == '-' && left != right && up != down;
    HBRUSH brush = (HBRUSH)GetStockObject(DC_BRUSH);
    COLORREF old = SetDCBrushColor(dc, color);
    if (glyph == '-') {
        RECT horizontal = {corner && !left ? x : bounds.left, y,
                           corner && !right ? x + weight : bounds.right, y + weight};
        FillRect(dc, &horizontal, brush);
    }
    if (glyph == '|' || corner) {
        RECT vertical = {x, corner && !up ? y : bounds.top, x + weight,
                         corner && !down ? y + weight : bounds.bottom};
        FillRect(dc, &vertical, brush);
    }
    SetDCBrushColor(dc, old);
}

void draw_cell(HDC dc, RECT bounds, int baseline, chtype cell, int dungeon_tile, int row, int col)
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
    if (ROGUE_CONNECTED_WALLS && dungeon_tile && (glyph == '-' || glyph == '|')) {
        const chtype *tile = view.frame + row * view.cols + col;
        ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &bounds, NULL, 0, NULL);
        draw_room_wall(dc, bounds, glyph,
            row > 1 ? tile[-view.cols] & A_CHARTEXT : 0,
            row < view.rows - 2 ? tile[view.cols] & A_CHARTEXT : 0,
            col > 0 ? tile[-1] & A_CHARTEXT : 0,
            col < view.cols - 1 ? tile[1] & A_CHARTEXT : 0, text_color);
        return;
    }
    ExtTextOutW(dc, bounds.left, bounds.top + baseline, ETO_OPAQUE | ETO_CLIPPED,
                &bounds, &glyph, 1, NULL);
}

static struct grid_layout grid_layout(RECT client)
{
    int width = client.right / (view.cols + sidebar_columns);
    int height = client.bottom / (view.rows + 1);
    int sidebar = is_map_visible() ? sidebar_columns * width : 0;
    return (struct grid_layout) {
        (client.right - view.cols * width + sidebar) / 2,
        (client.bottom - (view.rows + 1) * height) / 2,
        width, height
    };
}

static void execute_inventory_click(int index)
{
    const struct display_item *item = &view.status.items[index];
    enum item_action action = item->action;
    view.confirm_item = -1;
    if (action == ITEM_REMOVE_RING)
        clicked_hand = item->equipped == PACK_LEFT_RING ? 'l' : 'r';
    else if (action != ITEM_REMOVE_ARMOR)
        clicked_item = item->slot;
    pending_key = sidebar_command(action);
}

static void click_inventory(HWND hwnd, POINT point)
{
    if (!command_input || !is_map_visible())
        return;
    RECT client;
    GetClientRect(hwnd, &client);
    struct grid_layout grid = grid_layout(client);
    RECT footer = action_footer(grid);
    if (view.confirm_item >= 0 && PtInRect(&footer, point)) {
        if (point.x >= footer.right - 11 * grid.width &&
            point.x < footer.right - 5 * grid.width)
            execute_inventory_click(view.confirm_item);
        else if (point.x >= footer.right - 5 * grid.width)
            view.confirm_item = -1;
    } else {
        int index = inventory_at(grid, point);
        if (index < 0 || view.status.items[index].action == ITEM_NO_ACTION)
            view.confirm_item = -1;
        else if (sidebar_needs_confirmation(view.status.items[index].action))
            view.confirm_item = index;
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
        x < view.cols * grid.width && y < view.rows * grid.height) {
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
    if (x < 0 || x >= view.cols * grid.width ||
        y < grid.height || y >= (view.rows - 1) * grid.height)
        return -1;
    return (y / grid.height) * view.cols + x / grid.width;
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

    int row = index / view.cols, col = index % view.cols;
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

static int hover_index = -1;
static char hover_label[100];

static void refresh_hover(HWND hwnd)
{
    RECT client;
    hover_index = -1;
    if (!hwnd || !is_map_visible() || !view.tracking_mouse || !view.describe_tile)
        return;
    GetClientRect(hwnd, &client);
    int index = mouse_tile(grid_layout(client), view.mouse);
    if (index < 0)
        return;
    int glyph = view.frame[index] & A_CHARTEXT;
    const char *description = glyph == ' ' ? "no visible detail" : view.describe_tile(glyph);
    if (!description)
        return;
    hover_index = index;
    int row = index / view.cols, col = index % view.cols;
    const char *action = direction_input ?
        (screen_map_direction(row, col) ? "Aim" : NULL) :
        view.command_input ? screen_map_action(row, col).hint : NULL;

    snprintf(hover_label, sizeof(hover_label), "Look: %s%s%s", description,
                          action ? "  |  Click: " : "", action ? action : "");
}

static void draw_mouse_look(HDC dc, struct grid_layout grid, int baseline)
{
    int top = grid.top + view.rows * grid.height;
    RECT bounds = {grid.left, top, grid.left + view.cols * grid.width, top + grid.height};
    char depth[96];
    const char *zone = NULL;
#ifdef ROGUE_SOUND
    zone = snd_zone_name(view.status.dungeon_level);
#endif
    if (zone)
        snprintf(depth, sizeof depth, "Dungeon level %d (%s)", view.status.dungeon_level, zone);
    else
        snprintf(depth, sizeof depth, "Dungeon level %d", view.status.dungeon_level);
    int length = (int)strlen(depth);
    SIZE extent = {0};
    GetTextExtentPoint32A(dc, depth, length, &extent);
    int label_left = bounds.right - extent.cx;
    SetTextColor(dc, foreground);
    SetBkColor(dc, background);
    ExtTextOutA(dc, label_left, top + baseline, ETO_CLIPPED, &bounds, depth, length, NULL);
    bounds.right = max(bounds.left, label_left - grid.width);

    int hovered = view.tracking_mouse ? inventory_at(grid, view.mouse) : -1;
    if (hovered >= 0) {
        const struct display_item *item = &view.status.items[hovered];
        const char *text = screen_inventory_look(item->slot);
        if (text && bounds.right > bounds.left) {
            /* Grow upward from the Look line for long names and equipment notes. */
            UINT alignment = SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
            UINT format = DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX;
            RECT measured = bounds;
            int height = DrawTextA(dc, text, -1, &measured, format | DT_CALCRECT);
            bounds.top = max(grid.top, bounds.bottom - max(height, grid.height));
            SetDCBrushColor(dc, background);
            FillRect(dc, &bounds, (HBRUSH)GetStockObject(DC_BRUSH));
            SetTextColor(dc, item_color(item->glyph, foreground));
            DrawTextA(dc, text, -1, &bounds, format);
            SetTextAlign(dc, alignment);
        }
        return;
    }

    int index = hover_index;
    if (index < 0)
        return;
    int glyph = view.frame[index] & A_CHARTEXT;
    int tile_x = grid.left + (index % view.cols) * grid.width;
    int tile_y = grid.top + (index / view.cols) * grid.height;
    RECT tile = {tile_x, tile_y, tile_x + grid.width, tile_y + grid.height};
    SetDCBrushColor(dc, RGB(107, 129, 116));
    FrameRect(dc, &tile, (HBRUSH)GetStockObject(DC_BRUSH));

    SetTextColor(dc, glyph >= 'A' && glyph <= 'Z' ? enemy_color : item_color(glyph, foreground));
    SetBkColor(dc, background);
    ExtTextOutA(dc, grid.left, top + baseline, ETO_OPAQUE | ETO_CLIPPED,
                &bounds, hover_label, (UINT)strlen(hover_label), NULL);
}

/* Extend the shaft to the adjacent cell and keep the head on the map. */
static void draw_direction_arrows(HDC dc, struct grid_layout grid)
{
    if (!is_map_visible() || view.player_row < 0 || view.player_col < 0) return;
    int hover = view.tracking_mouse ? mouse_tile(grid, view.mouse) : -1;
    HGDIOBJ old_pen = SelectObject(dc, GetStockObject(DC_PEN));
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            int row = view.player_row + dy, col = view.player_col + dx;
            if ((!dx && !dy) || row < 1 || row >= view.rows - 1 || col < 0 || col >= view.cols)
                continue;
            int x = grid.left + col * grid.width + grid.width / 2;
            int y = grid.top + row * grid.height + grid.height / 2;
            int near_x = x, near_y = y;
            int end_row = row + dy, end_col = col + dx;
            int end_index = row * view.cols + col;
            if (end_row >= 1 && end_row < view.rows - 1 && end_col >= 0 && end_col < view.cols) {
                x += dx * grid.width;
                y += dy * grid.height;
                end_index = end_row * view.cols + end_col;
            }
            int radius = max(2, (min(grid.width, grid.height) - 2) / 2);
            int wing = max(2, radius * 2 / 3);
            int stem = max(1, radius / 4);
            /* Keep diagonal arrows inside the cell at small window sizes. */
            int tail = dx && dy ? radius - stem : radius;
            POINT arrow[] = {
                {x + dx*radius, y + dy*radius},
                {x - dy*wing, y + dx*wing},
                {x - dy*stem, y + dx*stem},
                {near_x - dx*tail - dy*stem, near_y - dy*tail + dx*stem},
                {near_x - dx*tail + dy*stem, near_y - dy*tail - dx*stem},
                {x + dy*stem, y - dx*stem},
                {x + dy*wing, y - dx*wing}
            };
            SetDCPenColor(dc, RGB(26, 72, 98));
            SetDCBrushColor(dc, (hover == row * view.cols + col || hover == end_index) ? RGB(220, 249, 255) : RGB(137, 218, 255));
            Polygon(dc, arrow, sizeof arrow / sizeof *arrow);
        }
    }
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
}

static void paint_game(HDC dc, RECT client, int aiming)
{
    struct grid_layout grid = grid_layout(client);
    int width = grid.width, height = grid.height;
    int left = grid.left, top = grid.top;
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
    int show_status = !console_visible && view.status_visible;
    int text_rows = view.rows - show_status;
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
        for (int col = 0; col < view.cols; ++col) {
            chtype cell = console_visible ? console_cell(row, col) : view.frame[row * view.cols + col];
            RECT bounds = { left + col * width, top + row * height,
                            left + (col + 1) * width, top + (row + 1) * height };
            int is_player = show_player && row == view.player_row && col == view.player_col;
            cell_background = band && row == highlight_row &&
                              col >= highlight_col0 && col <= highlight_col1 ?
                              hover_background : background;
            if (!is_player && cell != ' ')
                draw_cell(dc, bounds, baseline, cell, show_status && row > 0, row, col);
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
    draw_actors(dc, grid, baseline);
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
        draw_combat(dc, grid, &compact_metrics);
        if (previous)
            SelectObject(dc, previous);
        if (compact)
            DeleteObject(compact);
    }
    if (aiming) draw_direction_arrows(dc, grid);
    SetTextAlign(dc, old_alignment);
    if (old_font)
        SelectObject(dc, old_font);
    if (font)
        DeleteObject(font);
}

int display_capture_frame(unsigned char *pixels, const chtype *cells, int row, int col,
                          const struct display_status *status)
{
    if (!window) return 0;
    RECT bounds = {0, 0, frame_width, frame_height};
    BITMAPINFO info = {0};
    info.bmiHeader = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), frame_width, -frame_height, 1, 24};
    void *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    if (!bitmap) { if (dc) DeleteDC(dc); return 0; }
    HGDIOBJ old = SelectObject(dc, bitmap);
    struct render_view saved = view;
    int overlay = console_visible, cursor = cursor_visible, mouse = text_mouse;
    console_visible = cursor_visible = text_mouse = 0;
    view.frame = cells;
    view.player_row = row;
    view.player_col = col;
    view.status = *status;
    view.status_visible = 1;
    view.tracking_mouse = 0;
    view.confirm_item = -1;
    SetDCBrushColor(dc, background);
    FillRect(dc, &bounds, (HBRUSH)GetStockObject(DC_BRUSH));
    paint_game(dc, bounds, 0);
    GdiFlush();
    memcpy(pixels, bits, frame_bytes);
    view = saved;
    console_visible = overlay;
    cursor_visible = cursor;
    text_mouse = mouse;
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return 1;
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
    HBRUSH fill = CreateSolidBrush(background);
    FillRect(dc, &client, fill);
    DeleteObject(fill);

    if (mode_picker_active())
        paint_mode_picker(dc, client);
    else
        paint_game(dc, client, direction_input);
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
    if (mode_picker_active() && mode_picker_input(hwnd, message, key, data)) return 0;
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
        refresh_hover(hwnd);
        update_animation_timer(hwnd);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *limits = (MINMAXINFO *)data;
        RECT minimum = {0, 0, (view.cols + sidebar_columns) * 7, (view.rows + 1) * 13};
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
        int previous = view.tracking_mouse ? mouse_tile(grid, view.mouse) : -1;
        int previous_item = view.tracking_mouse ? inventory_at(grid, view.mouse) : -1;
        if (!view.tracking_mouse) {
            TRACKMOUSEEVENT tracking = {sizeof(tracking), TME_LEAVE, hwnd, 0};
            view.tracking_mouse = TrackMouseEvent(&tracking) != 0;
        }
        view.mouse = point;
        if (previous != mouse_tile(grid, point))
            refresh_hover(hwnd);
        if (text_mouse_active() && update_text_cell(hwnd, point))
            post_text_mouse();
        if (is_map_visible() && (mouse_tile(grid, view.mouse) != previous ||
                                 inventory_at(grid, view.mouse) != previous_item))
            InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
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
        if (view.confirm_item < 0)
            click_dungeon(hwnd, point);
        if (pending_key == ERR)
            click_inventory(hwnd, point);
        return 0;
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
        view.tracking_mouse = 0;
        refresh_hover(hwnd);
        if (text_mouse_active() && !text_down && text_row >= 0) {
            text_row = text_col = -1;
            post_text_mouse();
        }
        if (view.status_visible && !console_visible)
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
                view.confirm_item = -1;
            scroll_sidebar(grid, point, -3 * steps);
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
            view.confirm_item = -1;
            pending_key = movement_command(direction, command_input && shifted_direction(key, data));
        }
        return 0;
    }
    case WM_CHAR:
        if (view.confirm_item >= 0) {
            if (key == 'y' || key == 'Y') {
                execute_inventory_click(view.confirm_item);
                return 0;
            }
            view.confirm_item = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            if (key == 'n' || key == 'N' || key == 27)
                return 0;
        }
        if (key == '\t' && command_input && is_map_visible()) {
            if (view.status.swap_weapon && !(data & (1L << 30))) {
                clicked_item = view.status.swap_weapon;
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
    view.confirm_item = -1;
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
    refresh_hover(window);
    if (window)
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
    view.rows = row_count;
    view.cols = col_count;
    view.frame = cells;
    view.describe_tile = describe;
    view.tracking_mouse = 0;
    pending_key = ERR;
    console_visible = 0;
    view.status_visible = 0;
    sidebar_reset();
    sidebar_wheel = 0;
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW type = {0};
    type.style = CS_HREDRAW | CS_VREDRAW;
    type.lpfnWndProc = window_proc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    type.lpszClassName = window_class;
    RegisterClassW(&type);

    RECT size = {0, 0, (view.cols + sidebar_columns) * 10, (view.rows + 1) * 24};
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
    update_actor_motion(hud, hero_row, hero_col);
    view.player_row = hero_row;
    view.player_col = hero_col;
    view.status_visible = hud != NULL;
    if (view.status_visible)
        view.status = *hud;
    refresh_hover(window);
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
        view.player_row = view.player_col = -1;
        release_lamp();
        DestroyWindow(window);
        window = NULL;
    }
}

int display_key(int timeout_ms)
{
    /* Publish the input mode at a prompt. Intermediate turn redraws
     * keep the previous prompt's hover tint and action hint. */
    if (view.command_input != command_input) {
        view.command_input = command_input;
        refresh_hover(window);
        if (window && view.tracking_mouse)
            InvalidateRect(window, NULL, FALSE);
    }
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
