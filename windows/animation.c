#define WIN32_LEAN_AND_MEAN
#include "render_internal.h"
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <wchar.h>

static struct actor_motion hero_motion, mob_motion[sizeof(((struct display_status *)0)->actors) /
                                                    sizeof(struct display_actor)];

static double motion_progress(struct actor_motion m, ULONGLONG now)
{
    return m.duration && now - m.start < (ULONGLONG)m.duration ?
        (double)(now - m.start) / m.duration : 1.0;
}

struct actor_motion next_motion(const struct actor_motion *old, int row, int col, ULONGLONG now)
{
    if (!old || abs(row - old->row) > 1 || abs(col - old->col) > 1)
        return (struct actor_motion){row, col, row, col, 0, now};
    if (row == old->row && col == old->col)
        return *old;
    double t = motion_progress(*old, now);
    /* A burst of run steps can arrive before Windows paints a frame. Keep
     * the sprite within one prior step of its newest movement segment. */
    if (t < 1 && (old->from_row - old->row > 1 || old->row - old->from_row > 1 ||
                  old->from_col - old->col > 1 || old->col - old->from_col > 1))
        t = 1;
    return (struct actor_motion){old->from_row + t * (old->row - old->from_row),
        old->from_col + t * (old->col - old->from_col), row, col, t < 1 ? 21 : 45, now};
}

static void offset_motion(RECT *bounds, struct actor_motion m, ULONGLONG now)
{
    double remaining = 1 - motion_progress(m, now);
    OffsetRect(bounds, (int)((m.from_col - m.col) * remaining * (bounds->right - bounds->left)),
                       (int)((m.from_row - m.row) * remaining * (bounds->bottom - bounds->top)));
}
/* Premultiplied amber falloff, reused at every zoom and animation frame. */
enum { lamp_size = 96 };
static HDC lamp_dc;
static HBITMAP lamp_bitmap;

void release_lamp(void)
{
    if (lamp_dc) DeleteDC(lamp_dc);
    if (lamp_bitmap) DeleteObject(lamp_bitmap);
    lamp_dc = NULL;
    lamp_bitmap = NULL;
}

static int prepare_lamp(HDC dc)
{
    if (lamp_dc) return 1;
    BITMAPINFO info = {0};
    info.bmiHeader = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), lamp_size, -lamp_size, 1, 32};
    void *bits = NULL;
    lamp_dc = CreateCompatibleDC(dc);
    lamp_bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!lamp_dc || !lamp_bitmap || !SelectObject(lamp_dc, lamp_bitmap)) {
        release_lamp();
        return 0;
    }
    uint32_t *pixels = bits;
    for (int y = 0; y < lamp_size; ++y) {
        for (int x = 0; x < lamp_size; ++x) {
            double dx = (2*x + 1.0) / lamp_size - 1;
            double dy = (2*y + 1.0) / lamp_size - 1;
            double fade = 1 - dx*dx - dy*dy;
            unsigned alpha = fade > 0 ? (unsigned)(48 * fade * fade) : 0;
            pixels[y*lamp_size + x] = (alpha << 24) | (alpha << 16) |
                ((alpha * 183 / 255) << 8) | (alpha * 75 / 255);
        }
    }
    return 1;
}

static void draw_lamplight(HDC dc, struct grid_layout grid, ULONGLONG now)
{
    unsigned mask = current_view->status.lamp_tiles;
    if (!mask || !prepare_lamp(dc)) return;
    int w = grid.width, h = grid.height;
    int left = grid.left + (current_view->player_col - 1) * w;
    int top = grid.top + (current_view->player_row - 1) * h;
    int saved = SaveDC(dc);
    if (!saved) return;
    IntersectClipRect(dc, left, top, left + 3*w, top + 3*h);
    for (int i = 0; i < 9; ++i) {
        if (mask & (1u << i)) continue;
        int x = left + (i%3)*w, y = top + (i/3)*h;
        ExcludeClipRect(dc, x, y, x+w, y+h);
    }
    RECT origin = {left, top, left+w, top+h};
    offset_motion(&origin, hero_motion, now);
    GdiAlphaBlend(dc, origin.left, origin.top, 3*w, 3*h, lamp_dc, 0, 0, lamp_size, lamp_size,
                  (BLENDFUNCTION){AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    RestoreDC(dc, saved);
}

enum { combat_capacity = 24, combat_lifetime_ms = 850 };
static struct combat_popup {
    ULONGLONG started;
    int row, col, incoming, dr, dc;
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
static int shot_active(const struct shot_path *shot, ULONGLONG now)
{
    return shot->count > 1 && now - shot->started < (ULONGLONG)shot->duration;
}

int effects_active(ULONGLONG now)
{
    size_t last = (combat_next + combat_capacity - 1) % combat_capacity;
    int combat_active = is_map_visible() && combat_count > 0 &&
        now < combat_popups[last].started + combat_lifetime_ms;
    int shots_active = 0;
    if (is_map_visible())
        for (size_t i = 0; i < shot_capacity; ++i)
            shots_active |= shot_active(&shots[i], now);
    return combat_active || shots_active;
}

void rogue_show_combat(int row, int col, int source_row, int source_col, enum combat_feedback result, int incoming)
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
        start, row, col, incoming, (row > source_row) - (row < source_row),
        (col > source_col) - (col < source_col), result
    };
    combat_next = (combat_next + 1) % combat_capacity;
    if (combat_count < combat_capacity)
        ++combat_count;
    animation_changed();
}

enum { swing_ms = 144 };
static struct {
    ULONGLONG until;
    double heading;
    int icon, glyph;
} swing;

void display_swing(int dr, int dc, int icon, int glyph)
{
    swing.until = GetTickCount64() + swing_ms;
    swing.heading = atan2((double)dr, (double)dc);
    swing.icon = icon;
    swing.glyph = glyph;
    animation_changed();
}

static void draw_swing(HDC dc, RECT player, RECT dungeon, ULONGLONG now)
{
    if (now >= swing.until)
        return;
    double phase = 1.0 - (double)(swing.until - now) / swing_ms;
    double angle = swing.heading + (phase - 0.5) * 1.9;
    int width = player.right - player.left, height = player.bottom - player.top;
    double dx = cos(angle) * width, dy = sin(angle) * height;
    double x = player.left + width * .5, y = player.top + height * .5;
    int state = SaveDC(dc);
    if (!state)
        return;
    IntersectClipRect(dc, dungeon.left, dungeon.top, dungeon.right, dungeon.bottom);
    /* Inventory sprites point toward the upper right. Rotate about the
     * sprite center, which sweeps around the player's hand. */
    double rotation = angle + .7853981634;
    float c = (float)cos(rotation), s = (float)sin(rotation);
    int size = min(item_icon_pixels, max(8, (width + height) / 2));
    float half = size * .5f;
    XFORM pose = {c, s, -s, c,
        (float)(x + .72 * dx) - half * (c - s),
        (float)(y + .72 * dy) - half * (s + c)};
    if (SetGraphicsMode(dc, GM_ADVANCED) && SetWorldTransform(dc, &pose))
        draw_item_sprite(dc, 0, 0, size, swing.icon, item_color(swing.glyph, foreground));
    RestoreDC(dc, state);
}

void rogue_clear_combat(void)
{
    swing.until = 0;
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

    animation_changed();
}

void rogue_clear_shots(void)
{
    for (size_t i = 0; i < shot_capacity; ++i)
        shots[i].count = 0;
    recorded_shot.count = shot_next = 0;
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
                    grid.left + current_view->cols * grid.width, grid.top + (current_view->rows - 1) * grid.height};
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

static COLORREF combat_color(const struct combat_popup *popup, int strength)
{
    COLORREF color = popup->result == COMBAT_MISS ? RGB(178, 183, 191) :
        popup->incoming ? RGB(255, 116, 109) :
        popup->result == COMBAT_EXCELLENT ? RGB(244, 255, 28) : RGB(255, 203, 82);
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

void draw_combat(HDC dc, struct grid_layout grid, const TEXTMETRICW *font)
{
    if (!combat_count)
        return;
    ULONGLONG now = GetTickCount64();
    RECT dungeon = {grid.left, grid.top + grid.height,
                    grid.left + current_view->cols * grid.width, grid.top + (current_view->rows - 1) * grid.height};
    RECT placed[combat_capacity];
    size_t placed_count = 0;
    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_CENTER | TA_BASELINE | TA_NOUPDATECP);
    for (size_t i = 0; i < combat_count; ++i) {
        size_t index = (combat_next + combat_capacity - combat_count + i) % combat_capacity;
        const struct combat_popup *popup = &combat_popups[index];
        if (now < popup->started || now - popup->started >= combat_lifetime_ms ||
            popup->row <= 0 || popup->row >= current_view->rows - 1 ||
            popup->col < 0 || popup->col >= current_view->cols)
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
        int dr = popup->dr, dcol = popup->dc;
        if (!dr && !dcol)
            dr = popup->incoming ? 1 : -1;
        int half_width = (extent.cx + 5) / 2;
        int direction = dr ? dr : (popup->incoming ? 1 : -1);
        int top = tile_top + (grid.height - label_height) / 2 + dr * label_height / 2;
        /* Start on the target's outward edge, then drift away from the pair. */
        x += dcol * half_width;
        x += dcol * age * grid.width * 4 / (5 * combat_lifetime_ms);
        top += dr * age * grid.height * 4 / (5 * combat_lifetime_ms);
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

void update_actor_motion(const struct display_status *hud, int hero_row, int hero_col)
{
    ULONGLONG now = GetTickCount64();
    int continuous = hud && current_view->status_visible && current_view->status.dungeon_level == hud->dungeon_level;
    hero_motion = next_motion(continuous && current_view->player_row >= 0 ? &hero_motion : NULL, hero_row, hero_col, now);
    if (hud) {
        struct actor_motion next[sizeof(mob_motion) / sizeof(*mob_motion)];
        for (int i = 0; i < hud->actor_count; ++i) {
            const struct display_actor *a = &hud->actors[i];
            const struct actor_motion *previous = NULL;
            for (int j = 0; continuous && j < current_view->status.actor_count; ++j)
                if (current_view->status.actors[j].id == a->id) {
                    previous = &mob_motion[j];
                    break;
                }
            next[i] = next_motion(previous, a->row, a->col, now);
        }
        memcpy(mob_motion, next, hud->actor_count * sizeof(*next));
    }
}

void draw_actors(HDC dc, struct grid_layout grid, int baseline)
{
    int left = grid.left, top = grid.top, width = grid.width, height = grid.height;
    if (!is_map_visible() && !player_cell_visible())
        return;
    ULONGLONG motion_now = GetTickCount64();
    if (is_map_visible()) {
        /* Restore all destination backgrounds before drawing moving glyphs. */
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < current_view->status.actor_count; ++i) {
                struct display_actor a = current_view->status.actors[i];
                if (motion_progress(mob_motion[i], motion_now) >= 1)
                    continue;
                RECT tile = {left + a.col * width, top + a.row * height,
                             left + (a.col + 1) * width, top + (a.row + 1) * height};
                if (!pass)
                    draw_cell(dc, tile, baseline, a.under, 1, a.row, a.col);
                else {
                    offset_motion(&tile, mob_motion[i], motion_now);
                    WCHAR glyph = current_view->frame[a.row * current_view->cols + a.col] & A_CHARTEXT;
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, enemy_color);
                    ExtTextOutW(dc, tile.left, tile.top + baseline, ETO_CLIPPED, &tile, &glyph, 1, NULL);
                    SetBkMode(dc, OPAQUE);
                }
            }
        }
        draw_lamplight(dc, grid, motion_now);
        draw_shots(dc, grid, baseline);
    }
    if (player_cell_visible()) {
        RECT bounds = {left + current_view->player_col * width, top + current_view->player_row * height,
                       left + (current_view->player_col + 1) * width, top + (current_view->player_row + 1) * height};
        RECT dungeon = {left, top + height, left + current_view->cols * width, top + (current_view->rows - 1) * height};
        offset_motion(&bounds, hero_motion, motion_now);
        draw_swing(dc, bounds, dungeon, motion_now);
        draw_player_particles(dc, bounds, dungeon, motion_now);
        draw_player(dc, bounds, baseline, current_view->frame[current_view->player_row * current_view->cols + current_view->player_col]);
    }
}
