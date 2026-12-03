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
void rogue_show_combat(int row, int col, enum combat_feedback result, int incoming);
void rogue_clear_combat(void);
void rogue_begin_shot(int glyph);
void rogue_shot_point(double row, double col, int visible);
void rogue_end_shot(void);
void rogue_clear_shots(void);
#else
#define rogue_printf printf
#define rogue_putchar putchar
#endif

#endif
