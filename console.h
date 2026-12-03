#ifndef ROGUE_CONSOLE_H
#define ROGUE_CONSOLE_H

#include <stdio.h>

#ifdef ROGUE_WIN_SCREEN
int rogue_printf(const char *format, ...);
int rogue_putchar(int ch);
int rogue_console_prompt(const char *prompt);
void rogue_record_message(const char *message);
#else
#define rogue_printf printf
#define rogue_putchar putchar
#endif

#endif
