#ifndef ROGUE_WINDOWS_DISPLAY_H
#define ROGUE_WINDOWS_DISPLAY_H

#include "curses.h"
#include <stdint.h>

enum { display_pack_capacity = 23 };
enum display_equipment { PACK_ITEM, PACK_WEAPON, PACK_ARMOR, PACK_LEFT_RING, PACK_RIGHT_RING };
enum armor_comparison { ARMOR_UNMARKED, ARMOR_UPGRADE, ARMOR_UNKNOWN };
enum item_action {
    ITEM_NO_ACTION, ITEM_EAT, ITEM_DRINK, ITEM_READ, ITEM_WIELD, ITEM_WEAR, ITEM_REMOVE_ARMOR,
    ITEM_PUT_ON, ITEM_REMOVE_RING, ITEM_THROW, ITEM_ZAP
};

enum { display_mace_icon = 256, display_bow_icon, display_arrow_icon, display_dagger_icon,
       display_twosword_icon, display_dart_icon, display_star_icon, display_spear_icon };

struct display_item {
    char slot, glyph;
    int icon;
    enum display_equipment equipped;
    enum item_action action;
    enum armor_comparison armor_comparison;
    char name[64];
};

struct display_sighting {
    unsigned char glyph, enemy, distance;
};

struct display_status {
    unsigned lamp_tiles; /* 3x3 around the hero, in row-major order */
    int actor_count;
    struct display_actor {
        uintptr_t id;
        int row, col;
        chtype under;
    } actors[64];
    int dungeon_level, gold, armor, food, hunger;
    unsigned int strength, max_strength;
    int hp, hp_limit;
    int level, xp, xp_floor, xp_next;
    char swap_weapon;
    int item_count;
    struct display_item items[display_pack_capacity];
    int sighting_count;
    struct display_sighting sightings[24 * 80]; /* At most one per dungeon cell. */
};

struct display_map_action {
    char command, direction, item;
    const char *hint;
};

struct display_map_action screen_map_action(int row, int col);
const char *screen_inventory_look(char slot);
char screen_map_direction(int row, int col);

void display_open(int rows, int cols, const chtype *cells,
                  const char *(*describe)(int ch));
void display_present(int row, int col, int show_cursor, int hero_row, int hero_col,
                     const struct display_status *status);
int display_capture_frame(unsigned char *pixels, const chtype *cells, int hero_row, int hero_col,
                          const struct display_status *status);
void display_close(void);
void display_swing(int dr, int dc, int icon, int glyph);
int display_key(int timeout_ms);
void display_flush_keys(void);

#endif
