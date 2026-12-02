#ifndef ROGUE_WINDOWS_DISPLAY_H
#define ROGUE_WINDOWS_DISPLAY_H

#include "curses.h"

void display_open(int rows, int cols, const chtype *cells);
void display_present(int row, int col, int show_cursor);
void display_close(void);
int display_key(int timeout_ms);
void display_flush_keys(void);

#endif
