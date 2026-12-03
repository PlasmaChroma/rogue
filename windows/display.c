#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>

#include "display.h"
#include "../console.h"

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
static int inventory_offset, inventory_wheel;
enum { animation_timer = 1, animation_frame_ms = 33 };
static int animation_timer_running;
enum { combat_capacity = 24, combat_lifetime_ms = 850 };
static struct combat_popup {
    ULONGLONG started;
    int row, col, lane, incoming;
    enum combat_feedback result;
} combat_popups[combat_capacity];
static size_t combat_next, combat_count;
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
static const COLORREF foreground = RGB(212, 227, 210);
static const COLORREF highlight = RGB(237, 188, 104);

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

static void update_animation_timer(HWND hwnd)
{
    size_t last = (combat_next + combat_capacity - 1) % combat_capacity;
    int combat_active = is_map_visible() && combat_count > 0 &&
        GetTickCount64() - combat_popups[last].started < combat_lifetime_ms;
    int animate = !IsIconic(hwnd) && (player_cell_visible() || combat_active);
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
    int lane = 0;
    for (size_t i = 0; i < combat_count; ++i) {
        const struct combat_popup *popup = &combat_popups[i];
        if (popup->row == row && abs(popup->col - col) < 6 && now - popup->started < 240)
            ++lane;
    }
    combat_popups[combat_next] = (struct combat_popup) {
        now, row, col, lane % 3, incoming, result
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

static void draw_cell(HDC dc, RECT bounds, int baseline, chtype cell)
{
    WCHAR glyph = (WCHAR)(cell & A_CHARTEXT);
    int standout_cell = (cell & A_STANDOUT) != 0;
    SetTextColor(dc, standout_cell ? background : foreground);
    SetBkColor(dc, standout_cell ? highlight : background);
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

static RECT sidebar_bounds(struct grid_layout grid)
{
    return (RECT){grid.left - sidebar_columns * grid.width, grid.top,
                  grid.left - grid.width, grid.top + (rows + 1) * grid.height};
}

static int inventory_visible_rows(void)
{
    return rows + 1 - inventory_start_row;
}

static void scroll_inventory(int amount)
{
    int last = status.item_count - inventory_visible_rows();
    inventory_offset += amount;
    if (inventory_offset > last)
        inventory_offset = last;
    if (inventory_offset < 0)
        inventory_offset = 0;
}

static void sidebar_text(HDC dc, RECT line, int baseline, COLORREF color, const char *text)
{
    SetTextColor(dc, color);
    ExtTextOutA(dc, line.left, line.top + baseline, ETO_CLIPPED,
                &line, text, (UINT)strlen(text), NULL);
}

static void draw_sidebar(HDC dc, struct grid_layout grid, int baseline)
{
    static const char *const hunger[] = { "Normal", "Hungry", "Weak", "Faint" };
    static const char *const equipped[] = { "", "Weapon", "Armor", "Left ring", "Right ring" };
    int hunger_state = status.hunger >= 0 && status.hunger < 4 ? status.hunger : 0;
    WCHAR hp_label[28], xp_label[40];
    char details[96];
    swprintf(hp_label, sizeof(hp_label) / sizeof(*hp_label),
             L"HP %d/%d", status.hp, status.hp_limit);
    int xp_earned = status.xp - status.xp_floor;
    int xp_needed = status.xp_next - status.xp_floor;
    if (xp_needed > 0)
        swprintf(xp_label, sizeof(xp_label) / sizeof(*xp_label),
                 L"XP L%d %d/%d", status.level, xp_earned, xp_needed);
    else
        swprintf(xp_label, sizeof(xp_label) / sizeof(*xp_label),
                 L"XP L%d %d MAX", status.level, status.xp);
    RECT panel = sidebar_bounds(grid);
    SetBkColor(dc, RGB(24, 32, 32));
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &panel, NULL, 0, NULL);
    double hp_fraction = (double)status.hp / status.hp_limit;

    SetBkMode(dc, TRANSPARENT);
    RECT line = {panel.left + grid.width, panel.top, panel.right - grid.width,
                 panel.top + grid.height};
    sidebar_text(dc, line, baseline, highlight, "Character");
    RECT hp = {line.left, line.bottom + 1, line.right, line.bottom + grid.height - 1};
    RECT xp = {hp.left, hp.top + grid.height, hp.right, hp.bottom + grid.height};
    draw_meter(dc, hp, line.bottom + baseline, hp_fraction,
               hp_fraction <= 0.25 ? RGB(142, 51, 48) : RGB(32, 105, 72), hp_label);
    draw_meter(dc, xp, line.bottom + grid.height + baseline,
               xp_needed > 0 ? (double)xp_earned / xp_needed : 1.0,
               RGB(40, 95, 129), xp_label);

    OffsetRect(&line, 0, 3 * grid.height);
    snprintf(details, sizeof(details), "Dungeon level %d", status.dungeon_level);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, grid.height);
    snprintf(details, sizeof(details), "Strength      %u/%u", status.strength, status.max_strength);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, grid.height);
    snprintf(details, sizeof(details), "Armor class   %d", status.armor);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, grid.height);
    snprintf(details, sizeof(details), "Gold          %d", status.gold);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, grid.height);
    snprintf(details, sizeof(details), "Food %d (%s)", status.food, hunger[hunger_state]);
    COLORREF food_color = hunger_state >= 2 ? RGB(255, 151, 137) :
        hunger_state == 1 ? highlight : foreground;
    sidebar_text(dc, line, baseline, food_color, details);

    OffsetRect(&line, 0, 2 * grid.height);
    int end = inventory_offset + inventory_visible_rows();
    if (end > status.item_count)
        end = status.item_count;
    if (status.item_count > inventory_visible_rows())
        snprintf(details, sizeof(details), "Inventory %d-%d of %d",
                 inventory_offset + 1, end, status.item_count);
    else
        snprintf(details, sizeof(details), "Inventory (%d)", status.item_count);
    sidebar_text(dc, line, baseline, highlight, details);
    for (int i = inventory_offset; i < end; ++i) {
        const struct display_item *item = &status.items[i];
        OffsetRect(&line, 0, grid.height);
        int length = item->equipped == PACK_ITEM ?
            snprintf(details, sizeof(details), "%c) %s", item->slot, item->name) :
            snprintf(details, sizeof(details), "%c) %s: %s", item->slot,
                     equipped[item->equipped], item->name);
        int text_columns = sidebar_columns - 3;
        if (length > text_columns)
            memcpy(details + text_columns - 3, "...", 4);
        sidebar_text(dc, line, baseline,
                     item->equipped == PACK_ITEM ? foreground : highlight, details);
    }
    SetBkMode(dc, OPAQUE);
}

static COLORREF combat_color(const struct combat_popup *popup, int strength)
{
    COLORREF color = popup->result == COMBAT_EXCELLENT ? RGB(255, 221, 90) :
        popup->result == COMBAT_MISS ? RGB(178, 183, 191) :
        popup->incoming ? RGB(255, 151, 137) : RGB(196, 240, 181);
    return RGB(18 + (GetRValue(color) - 18) * strength / 255,
               24 + (GetGValue(color) - 24) * strength / 255,
               25 + (GetBValue(color) - 25) * strength / 255);
}

static void draw_combat(HDC dc, struct grid_layout grid, int baseline, int ascent)
{
    ULONGLONG now = GetTickCount64();
    RECT dungeon = {grid.left, grid.top + grid.height,
                    grid.left + cols * grid.width, grid.top + (rows - 1) * grid.height};
    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_CENTER | TA_BASELINE | TA_NOUPDATECP);
    for (size_t i = 0; i < combat_count; ++i) {
        size_t index = (combat_next + combat_capacity - combat_count + i) % combat_capacity;
        const struct combat_popup *popup = &combat_popups[index];
        ULONGLONG elapsed = now - popup->started;
        if (elapsed >= combat_lifetime_ms || popup->row <= 0 || popup->row >= rows - 1 ||
            popup->col < 0 || popup->col >= cols)
            continue;

        int age = (int)elapsed;
        const WCHAR *label = popup->result == COMBAT_EXCELLENT ? L"Excellent hit" :
            popup->result == COMBAT_MISS ? L"Miss" : L"Hit";
        int length = (int)wcslen(label);
        int x = grid.left + popup->col * grid.width + grid.width / 2;
        int side_padding = (length + 1) * grid.width / 2;
        if (x < dungeon.left + side_padding)
            x = dungeon.left + side_padding;
        if (x > dungeon.right - side_padding)
            x = dungeon.right - side_padding;
        int y = grid.top + popup->row * grid.height + baseline -
            grid.height / 2 - popup->lane * grid.height -
            age * grid.height * 3 / (2 * combat_lifetime_ms);
        if (y < dungeon.top + ascent)
            y = dungeon.top + ascent;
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

static int mouse_tile(struct grid_layout grid, POINT point)
{
    int x = point.x - grid.left;
    int y = point.y - grid.top;
    if (x < 0 || x >= cols * grid.width ||
        y < grid.height || y >= (rows - 1) * grid.height)
        return -1;
    return (y / grid.height) * cols + x / grid.width;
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

    char label[100];
    int length = snprintf(label, sizeof(label), "Look: %s", description);
    if (length < 0)
        return;
    if (length >= (int)sizeof(label))
        length = (int)sizeof(label) - 1;
    int top = grid.top + rows * grid.height;
    RECT bounds = {grid.left, top, grid.left + cols * grid.width, top + grid.height};
    SetTextColor(dc, foreground);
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
    for (int row = 0; row < text_rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            chtype cell = console_visible ? console_cell(row, col) : frame[row * cols + col];
            RECT bounds = { left + col * width, top + row * height,
                            left + (col + 1) * width, top + (row + 1) * height };
            int is_player = show_player && row == player_row && col == player_col;
            if (!is_player && cell != ' ')
                draw_cell(dc, bounds, baseline, cell);
            if (!console_visible && !is_player && cursor_visible &&
                cursor_row == row && cursor_col == col) {
                bounds.top = bounds.bottom - 2;
                HBRUSH cursor = CreateSolidBrush(highlight);
                FillRect(dc, &bounds, cursor);
                DeleteObject(cursor);
            }
        }
    }
    if (show_status)
        draw_sidebar(dc, grid, baseline);
    if (show_player) {
        RECT bounds = {left + player_col * width, top + player_row * height,
                       left + (player_col + 1) * width, top + (player_row + 1) * height};
        RECT dungeon = {left, top + height, left + cols * width, top + (rows - 1) * height};
        draw_player_particles(dc, bounds, dungeon, GetTickCount64());
        draw_player(dc, bounds, baseline, frame[player_row * cols + player_col]);
    }
    if (show_status)
        draw_mouse_look(dc, grid, baseline);
    if (show_status && combat_count > 0)
        draw_combat(dc, grid, baseline, metrics.tmAscent);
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

static int movement_command(int direction, int run)
{
    switch (direction) {
    case KEY_LEFT:  return run ? 'H' : 'h';
    case KEY_RIGHT: return run ? 'L' : 'l';
    case KEY_UP:    return run ? 'K' : 'k';
    case KEY_DOWN:  return run ? 'J' : 'j';
    case KEY_HOME:  return run ? 'Y' : 'y';
    case KEY_END:   return run ? 'B' : 'b';
    case KEY_PPAGE: return run ? 'U' : 'u';
    case KEY_NPAGE: return run ? 'N' : 'n';
    default:        return direction;
    }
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
        if (!tracking_mouse) {
            TRACKMOUSEEVENT tracking = {sizeof(tracking), TME_LEAVE, hwnd, 0};
            tracking_mouse = TrackMouseEvent(&tracking) != 0;
        }
        mouse = point;
        if (status_visible && !console_visible && mouse_tile(grid, mouse) != previous)
            InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_mouse = 0;
        if (status_visible && !console_visible)
            InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        if (!is_map_visible())
            break;
        POINT point = {GET_X_LPARAM(data), GET_Y_LPARAM(data)};
        RECT client;
        ScreenToClient(hwnd, &point);
        GetClientRect(hwnd, &client);
        RECT panel = sidebar_bounds(grid_layout(client));
        if (PtInRect(&panel, point)) {
            inventory_wheel += GET_WHEEL_DELTA_WPARAM(key);
            int steps = inventory_wheel / WHEEL_DELTA;
            inventory_wheel %= WHEEL_DELTA;
            scroll_inventory(-3 * steps);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN: {
        int direction = movement_key(key);
        if (console_visible && !console_prompt_active)
            scroll_history(hwnd, direction);
        else if (!console_visible && direction != ERR)
            pending_key = movement_command(direction, shifted_direction(key, data));
        return 0;
    }
    case WM_CHAR:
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
    inventory_offset = inventory_wheel = 0;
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
    if (status_visible) {
        status = *hud;
        scroll_inventory(0);
    }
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
