#ifndef ROGUE_MODE_PICKER_H
#define ROGUE_MODE_PICKER_H
#include <windows.h>
enum picker_action { PICK_EXIT, PICK_CLASSIC, PICK_CAMPAIGN, PICK_SHOP, PICK_HEALTH, PICK_FOOD, PICK_BACK };
enum { perk_max_rank = 10 };
int perk_price(int action, int rank);
HWND mode_picker_window(void);
int mode_picker_active(void);
void paint_mode_picker(HDC dc, RECT client);
int mode_picker_input(HWND hwnd, UINT message, WPARAM key, LPARAM data);
int run_mode_picker(const char *classic, const char *campaign, int available, int active,
                    int gold, int health, int food, int shop);
int read_mode_preview(const char *path, unsigned char *cells, int rows, int cols);
#endif
