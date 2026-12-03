#ifndef ROGUE_CONSOLE_H
#define ROGUE_CONSOLE_H

#include <stdio.h>

#ifdef ROGUE_WIN_SCREEN
int rogue_printf(const char *format, ...);
int rogue_putchar(int ch);
int rogue_console_prompt(const char *prompt);
void rogue_record_message(const char *message);
void rogue_set_close_handler(const char *(*handler)(void));
void rogue_set_text_input(int enabled);
void rogue_set_command_input(int enabled);
int rogue_take_clicked_item(void);
int rogue_take_clicked_hand(void);
void rogue_set_direction_input(int enabled);
int rogue_take_clicked_direction(void);
void rogue_remember_zap(char slot);
enum combat_feedback { COMBAT_MISS, COMBAT_HIT, COMBAT_EXCELLENT };
void rogue_show_combat(int row, int col, int source_row, int source_col, enum combat_feedback result, int incoming);
void rogue_clear_combat(void);
void rogue_show_swing(int dr, int dc, int type, int subtype);
void rogue_begin_shot(int glyph);
void rogue_shot_point(double row, double col, int visible);
void rogue_end_shot(void);
void rogue_clear_shots(void);
/*
 * Mouse on text screens (e.g. options).  While enabled, hovering over a
 * new text cell, pressing/releasing the left button, or turning the
 * wheel makes the next key read return ROGUE_MOUSE_KEY; then
 * rogue_text_mouse() says where the mouse is (row/col -1 if off the
 * text), whether the button is down, and how many wheel notches turned
 * since the last call (positive = away from the user).
 */
#define ROGUE_MOUSE_KEY 0x1E
void rogue_set_text_mouse(int enabled);
void rogue_text_mouse(int *row, int *col, int *down, int *wheel);
/* subtle background band behind text cells col0..col1 of row (-1 = none) */
void rogue_text_highlight(int row, int col0, int col1);
void rogue_volume_slider(int id, int row, int col, int cells, int value);
int rogue_volume_at_pointer(int id);
/* Windows "Save As" dialog; 1 and path set if the player chose a file */
int rogue_choose_save_file(char *path, int size);
#else
#define rogue_printf printf
#define rogue_putchar putchar
#endif

#endif
