#ifndef ROGUE_RENDER_INTERNAL_H
#define ROGUE_RENDER_INTERNAL_H
#include <windows.h>
#include "display.h"
#include "../console.h"

struct grid_layout {
    int left, top, width, height;
};

struct actor_motion {
    double from_row, from_col;
    int row, col, duration;
    ULONGLONG start;
};
struct render_view {
    const chtype *frame;
    const char *(*describe_tile)(int ch);
    int rows, cols;
    POINT mouse;
    int tracking_mouse;
    int player_row, player_col;
    struct display_status status;
    int status_visible;
    int command_input, confirm_item;
};
extern const struct render_view *const current_view;
extern const COLORREF background;
extern const COLORREF foreground;
extern const COLORREF highlight;
extern const COLORREF enemy_color;
enum { sidebar_columns = 30, inventory_start_row = 6 };

int player_cell_visible(void);
int is_map_visible(void);
COLORREF item_color(int glyph, COLORREF fallback);
void draw_room_wall(HDC dc, RECT bounds, int glyph, int north, int south, int west, int east, COLORREF color);
void draw_cell(HDC dc, RECT bounds, int baseline, chtype cell, int dungeon_tile, int row, int col);
void animation_changed(void);
int effects_active(ULONGLONG now);
struct actor_motion next_motion(const struct actor_motion *old, int row, int col, ULONGLONG now);
void update_actor_motion(const struct display_status *hud, int hero_row, int hero_col);
void release_lamp(void);
void draw_actors(HDC dc, struct grid_layout grid, int baseline);
void draw_combat(HDC dc, struct grid_layout grid, const TEXTMETRICW *font);
enum { item_icon_pixels = 32 };
void draw_item_sprite(HDC dc, int left, int top, int size, int icon, COLORREF color);
void sidebar_reset(void);
RECT sidebar_bounds(struct grid_layout grid);
void scroll_sidebar(struct grid_layout grid, POINT point, int amount);
int inventory_at(struct grid_layout grid, POINT point);
RECT action_footer(struct grid_layout grid);
void draw_sidebar(HDC dc, struct grid_layout grid, const TEXTMETRICW *font);
char sidebar_command(enum item_action action);
int sidebar_needs_confirmation(enum item_action action);
#endif
