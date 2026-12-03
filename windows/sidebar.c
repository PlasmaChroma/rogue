#define WIN32_LEAN_AND_MEAN
#include "render_internal.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "item_icons.h"
#ifdef ROGUE_SOUND
#include "sound.h"
#endif
#include "../food.h"

static const COLORREF sidebar_background = RGB(24, 32, 32);
static const COLORREF swap_highlight = RGB(242, 230, 174);
static const COLORREF wielded_highlight = RGB(255, 216, 96);
static int sidebar_offset;
void sidebar_reset(void) { sidebar_offset = 0; }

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

RECT sidebar_bounds(struct grid_layout grid)
{
    return (RECT){grid.left - sidebar_columns * grid.width, grid.top,
                  grid.left - grid.width, grid.top + (current_view->rows + 1) * grid.height};
}

static int sidebar_row_height(int cell_height)
{
    return cell_height > 1 ? cell_height * 5 / 6 : 1;
}

int sidebar_visible_rows(int cell_height)
{
    return (current_view->rows + 1) * cell_height / sidebar_row_height(cell_height) -
        inventory_start_row - 1;
}

void scroll_sidebar(int amount, int visible_rows)
{
    int sightings = current_view->status.enemies.kinds + current_view->status.floor_items.kinds;
    int last = current_view->status.item_count + (sightings ? sightings + 2 : 0) - visible_rows;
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

int inventory_at(struct grid_layout grid, POINT point)
{
    if (!current_view->command_input || !is_map_visible())
        return -1;
    RECT panel = sidebar_bounds(grid);
    if (!PtInRect(&panel, point))
        return -1;
    int row = (point.y - panel.top) / sidebar_row_height(grid.height) - inventory_start_row;
    if (row < 0 || row >= sidebar_visible_rows(grid.height) ||
        sidebar_offset + row >= current_view->status.item_count)
        return -1;
    return sidebar_offset + row;
}

RECT action_footer(struct grid_layout grid)
{
    RECT footer = sidebar_bounds(grid);
    footer.top = footer.bottom - sidebar_row_height(grid.height);
    footer.left += grid.width;
    footer.right -= grid.width;
    return footer;
}

static void draw_item_action(HDC dc, struct grid_layout grid, int baseline, int hovered)
{
    if (!current_view->command_input)
        return;
    RECT footer = action_footer(grid);
    int item = current_view->confirm_item >= 0 ? current_view->confirm_item : hovered;
    if (item < 0 || item >= current_view->status.item_count || current_view->status.items[item].action == ITEM_NO_ACTION)
        return;

    char label[32];
    const char *verb = item_actions[current_view->status.items[item].action].verb;
    if (current_view->confirm_item < 0) {
        snprintf(label, sizeof(label), "Click to %s", verb);
        sidebar_text(dc, footer, baseline, highlight, label);
        return;
    }
    snprintf(label, sizeof(label), "%s %c)?", verb, current_view->status.items[item].slot);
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
        const char *description = sightings->descriptions[glyph];
        if (!description)
            description = "";
        if (count == 1)
            snprintf(text, sizeof(text), "%c  %s", glyph, description);
        else
            snprintf(text, sizeof(text), "%c  %s x%d", glyph, description, count);
        sidebar_text(dc, *line, baseline, item_color(glyph, color), text);
    }
}

void draw_sidebar(HDC dc, struct grid_layout grid, const TEXTMETRICW *font)
{
    static const char *const hunger[] = { "Normal", "Hungry", "Weak", "Faint" };
    int hunger_state = current_view->status.hunger >= 0 && current_view->status.hunger < 4 ? current_view->status.hunger : 0;
    WCHAR hp_label[28], xp_label[40];
    char details[96];
    swprintf(hp_label, sizeof(hp_label) / sizeof(*hp_label),
             L"HP %d/%d", current_view->status.hp, current_view->status.hp_limit);
    int xp_earned = current_view->status.xp - current_view->status.xp_floor;
    int xp_needed = current_view->status.xp_next - current_view->status.xp_floor;
    if (xp_needed > 0)
        swprintf(xp_label, sizeof(xp_label) / sizeof(*xp_label),
                 L"XP %d/%d", xp_earned, xp_needed);
    else
        swprintf(xp_label, sizeof(xp_label) / sizeof(*xp_label),
                 L"XP %d MAX", current_view->status.xp);
    RECT panel = sidebar_bounds(grid);
    SetBkColor(dc, sidebar_background);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &panel, NULL, 0, NULL);
    double hp_fraction = (double)current_view->status.hp / current_view->status.hp_limit;

    SetBkMode(dc, TRANSPARENT);
    int height = sidebar_row_height(grid.height);
    int baseline = (height - font->tmHeight) / 2 + font->tmAscent;
    int visible_rows = sidebar_visible_rows(grid.height);
    scroll_sidebar(0, visible_rows);
    RECT line = {panel.left + grid.width, panel.top, panel.right - grid.width,
                 panel.top + height};
    snprintf(details, sizeof(details), "Character [Level %d]", current_view->status.level);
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
                     L"Food %d/%d", current_view->status.food, STOMACHSIZE);
        else
            swprintf(food_label, sizeof(food_label) / sizeof(*food_label),
                     L"Food %d - %S", current_view->status.food, hunger[hunger_state]);
        // green like the food icon, amber when Hungry, red when Weak/Faint
        draw_meter(dc, bar, line.bottom + 2 * height + baseline - marker_height / 2, (double)current_view->status.food / STOMACHSIZE,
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
#ifdef ROGUE_SOUND
    const char *zone = snd_zone_name(current_view->status.dungeon_level);
    if (zone != NULL)
        snprintf(details, sizeof(details), "Dungeon level %d (%s)", current_view->status.dungeon_level, zone);
    else
#endif
    snprintf(details, sizeof(details), "Dungeon level %d", current_view->status.dungeon_level);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, height);
    snprintf(details, sizeof(details), "Strength      %u/%u", current_view->status.strength, current_view->status.max_strength);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, height);
    snprintf(details, sizeof(details), "Armor class   %d", current_view->status.armor);
    sidebar_text(dc, line, baseline, foreground, details);
    OffsetRect(&line, 0, height);
    snprintf(details, sizeof(details), "Gold          %d", current_view->status.gold);
    sidebar_text(dc, line, baseline, foreground, details);

    OffsetRect(&line, 0, 2 * height);
    int end = sidebar_offset + visible_rows;
    int pack_end = end < current_view->status.item_count ? end : current_view->status.item_count;
    if (sidebar_offset > 0 && sidebar_offset >= current_view->status.item_count)
        details[0] = '\0';
    else if (current_view->status.item_count > visible_rows)
        snprintf(details, sizeof(details), "Inventory %d-%d of %d",
                 sidebar_offset + 1, pack_end, current_view->status.item_count);
    else
        snprintf(details, sizeof(details), "Inventory (%d)", current_view->status.item_count);
    sidebar_text(dc, line, baseline, highlight, details);
    int hovered = current_view->tracking_mouse ? inventory_at(grid, current_view->mouse) : -1;
    for (int i = sidebar_offset; i < pack_end; ++i) {
        const struct display_item *item = &current_view->status.items[i];
        OffsetRect(&line, 0, height);
        const char *prefix = item->equipped == PACK_LEFT_RING ? "Left ring: " :
                             item->equipped == PACK_RIGHT_RING ? "Right ring: " : "";
        int length = snprintf(details, sizeof(details), "%c) %s%s", item->slot, prefix, item->name);
        RECT name = line;
        name.left += 2 * grid.width + grid.width / 2;
        RECT badge = line;
        SIZE badge_size;
        int show_tab = item->slot == current_view->status.swap_weapon &&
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
        int focused = i == current_view->confirm_item || (i == hovered && item->action != ITEM_NO_ACTION);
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
    if (current_view->status.enemies.kinds || current_view->status.floor_items.kinds) {
        int position = current_view->status.item_count;
        if (position >= sidebar_offset && position < end)
            OffsetRect(&line, 0, height);
        if (++position >= sidebar_offset && position < end) {
            OffsetRect(&line, 0, height);
            sidebar_text(dc, line, baseline, highlight, "Seen");
        }
        ++position;
        draw_sightings(dc, &line, baseline, height, end, &position,
                       &current_view->status.enemies, enemy_color, 0);
        draw_sightings(dc, &line, baseline, height, end, &position,
                       &current_view->status.floor_items, foreground, current_view->status.enemies.kinds != 0);
    }
    draw_item_action(dc, grid, baseline, hovered);
    SetBkMode(dc, OPAQUE);
}


char sidebar_command(enum item_action action) { return item_actions[action].command; }
int sidebar_needs_confirmation(enum item_action action) { return item_actions[action].confirm; }
