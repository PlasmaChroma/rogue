#ifndef ROGUE_WINDOWS_DISPLAY_H
#define ROGUE_WINDOWS_DISPLAY_H

#include "curses.h"

enum { display_pack_capacity = 23 };
enum display_equipment { PACK_ITEM, PACK_WEAPON, PACK_ARMOR, PACK_LEFT_RING, PACK_RIGHT_RING };

struct display_item {
    char slot;
    enum display_equipment equipped;
    char name[64];
};

struct display_status {
    int dungeon_level, gold, armor, food, hunger;
    unsigned int strength, max_strength;
    int hp, hp_limit;
    int level, xp, xp_floor, xp_next;
    int item_count;
    struct display_item items[display_pack_capacity];
};

void display_open(int rows, int cols, const chtype *cells,
                  const char *(*describe)(int ch));
void display_present(int row, int col, int show_cursor, int hero_row, int hero_col,
                     const struct display_status *status);
void display_close(void);
int display_key(int timeout_ms);
void display_flush_keys(void);

#endif
