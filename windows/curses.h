#ifndef ROGUE_WINDOWS_CURSES_H
#define ROGUE_WINDOWS_CURSES_H

#include <conio.h>
#include <stdbool.h>
#include <stdio.h>

typedef unsigned int chtype;
typedef struct rogue_window WINDOW;

extern WINDOW *stdscr, *curscr;
extern int LINES, COLS;

#define TRUE 1
#define FALSE 0
#define ERR (-1)
#define A_CHARTEXT 255
#define A_STANDOUT 256
enum { KEY_LEFT = 256, KEY_RIGHT, KEY_UP, KEY_DOWN, KEY_HOME, KEY_END,
       KEY_PPAGE, KEY_NPAGE, KEY_A1, KEY_A3, KEY_C1, KEY_C3, KEY_B2 };

WINDOW *initscr(void);
WINDOW *newwin(int rows, int cols, int y, int x);
WINDOW *subwin(WINDOW *parent, int rows, int cols, int y, int x);
int delwin(WINDOW *win);
int endwin(void);
int isendwin(void);
int wmove(WINDOW *win, int y, int x);
int mvwin(WINDOW *win, int y, int x);
int wrefresh(WINDOW *win);
int wclrtoeol(WINDOW *win);
int werase(WINDOW *win);
int waddch(WINDOW *win, chtype ch);
int waddstr(WINDOW *win, const char *str);
int wprintw(WINDOW *win, const char *format, ...);
int mvwprintw(WINDOW *win, int y, int x, const char *format, ...);
chtype winch(WINDOW *win);
int getcury(WINDOW *win);
int getcurx(WINDOW *win);
int getmaxy(WINDOW *win);
int getmaxx(WINDOW *win);
int flushinp(void);
#define touchwin(win) ((void)(win))
#define clearok(win,enabled) ((void)(win), (void)(enabled))
void leaveok(WINDOW *win, int enabled);
void wstandout(WINDOW *win);
void wstandend(WINDOW *win);
int screen_getch(void);
#define getch() screen_getch()
int wgetnstr(WINDOW *win, char *str, int limit);
void halfdelay(int tenths);
const char *unctrl(chtype ch);

#define getyx(win,y,x) ((y) = getcury(win), (x) = getcurx(win))
#define move(y,x) wmove(stdscr,y,x)
#define refresh() wrefresh(stdscr)
#define clrtoeol() wclrtoeol(stdscr)
#define wclear(win) werase(win)
#define clear() werase(stdscr)
#define addch(ch) waddch(stdscr,ch)
#define addstr(str) waddstr(stdscr,str)
#define printw(...) wprintw(stdscr,__VA_ARGS__)
#define mvprintw(...) mvwprintw(stdscr,__VA_ARGS__)
#define inch() winch(stdscr)
#define mvwaddch(win,y,x,ch) (wmove(win,y,x) == ERR ? ERR : waddch(win,ch))
#define mvaddch(y,x,ch) mvwaddch(stdscr,y,x,ch)
#define mvaddstr(y,x,str) (move(y,x) == ERR ? ERR : addstr(str))
#define mvwinch(win,y,x) (wmove(win,y,x) == ERR ? (chtype)ERR : winch(win))
#define mvinch(y,x) mvwinch(stdscr,y,x)
#define standout() wstandout(stdscr)
#define standend() wstandend(stdscr)
#define keypad(win,enabled) ((void)(win), (void)(enabled))
#define idlok(win,enabled) ((void)(win), (void)(enabled))
#define noecho() ((void)0)
#define raw() halfdelay(0)
#define nocbreak() halfdelay(0)
static __inline int baudrate(void) { return 9600; }
#define mvcur(oldy,oldx,y,x) wmove(curscr,y,x)
#define erasechar() 8
#define killchar() 21

#endif
