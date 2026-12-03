#define WIN32_LEAN_AND_MEAN
#include <windowsx.h>
#include <stdio.h>
#include <stdlib.h>
#include "checkpoint.h"
#include "mode_picker.h"
#include "render_internal.h"

enum { rows = 24, cols = 80 };
struct slot_preview { int occupied, readable; unsigned char *frame; unsigned char cells[rows * cols]; };
static struct slot_preview slots[2];
static int active, shopping, balance, profile_ok, hp_rank, food_rank, focus, result;
static RECT buttons[PICK_BACK + 1];
static int enabled[PICK_BACK + 1];

int mode_picker_active(void) { return active; }

static void label(HDC dc, RECT box, const char *s, COLORREF color, int height)
{
    HFONT font = CreateFontA(-height, 0, 0, 0, FW_MEDIUM, 0, 0, 0, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, "Consolas");
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextA(dc, s, -1, &box, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, old);
    DeleteObject(font);
}

static void outline(HDC dc, RECT r, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    FrameRect(dc, &r, brush);
    DeleteObject(brush);
}

static void thumbnail(HDC dc, RECT box, const struct slot_preview *slot)
{
    if (slot->frame) {
        int w = min(box.right - box.left - 8, (box.bottom - box.top - 8) * frame_width / frame_height);
        int h = w * frame_height / frame_width;
        BITMAPINFO info = {0};
        info.bmiHeader = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), frame_width, -frame_height, 1, 24};
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, NULL);
        StretchDIBits(dc, (box.left + box.right - w)/2, (box.top + box.bottom - h)/2,
                      w, h, 0, 0, frame_width, frame_height, slot->frame, &info, DIB_RGB_COLORS, SRCCOPY);
        return;
    }
    int cw = max(1, (box.right - box.left - 12) / cols);
    int ch = min(2 * cw + 1, (box.bottom - box.top - 12) / rows);
    int left = (box.left + box.right - cw * cols) / 2;
    int top = (box.top + box.bottom - ch * rows) / 2;
    HFONT font = CreateFontA(ch,cw,0,0,FW_NORMAL,0,0,0,ANSI_CHARSET,OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,FIXED_PITCH,"Consolas");
    HGDIOBJ old = SelectObject(dc, font);
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < cols; ++col) {
            char c = (char)slot->cells[row * cols + col];
            if (c <= ' ') continue;
            SetTextColor(dc, c == '@' ? RGB(255,211,82) :
                (c >= 'A' && c <= 'Z' ? enemy_color : item_color(c, foreground)));
            TextOutA(dc, left + col*cw, top + row*ch, &c, 1);
        }
    SelectObject(dc, old);
    DeleteObject(font);
}

static void button(HDC dc, int id, RECT r, const char *caption)
{
    COLORREF color = !enabled[id] ? RGB(125,125,125) : focus == id ? RGB(255,211,82) : foreground;
    buttons[id] = r;
    outline(dc, r, color);
    if (caption) label(dc, r, caption, color, 19);
}

void paint_mode_picker(HDC dc, RECT client)
{
    int width = client.right - 24;
    int preview_height = min(client.bottom - 134, width * (rows - 2) / cols);
    int mid = client.right / 2;
    int top = max(8, (client.bottom - (shopping ? 314 : preview_height + 118)) / 2);
    SetBkMode(dc, TRANSPARENT);
    char gold[80];
    snprintf(gold, sizeof gold, "Banked gold: %d", balance);
    if (shopping) {
        RECT box = {mid-width/3, top, mid+width/3, top+38};
        label(dc, box, "Purchase Perks", foreground, 27);
        OffsetRect(&box, 0, 38);
        label(dc, box, gold, RGB(255,211,82), 18);
        OffsetRect(&box, 0, 40);
        for (int id = PICK_HEALTH; id <= PICK_FOOD; ++id) {
            int hp = id == PICK_HEALTH, rank = hp ? hp_rank : food_rank;
            char text[96];
            const char *name = hp ? "+2 starting and maximum HP" : "+200 starting food";
            if (rank == 3) snprintf(text, sizeof text, "%s  |  3/3", name);
            else snprintf(text, sizeof text, "%s  |  %d/3  |  %d gold", name, rank, (hp ? 100 : 75)*(rank+1));
            button(dc, id, box, text);
            OffsetRect(&box, 0, 48);
        }
        button(dc, PICK_BACK, box, "Back");
        return;
    }
    for (int i = 0; i < 2; ++i) {
        int left = mid - width/2 + i*(width/2+8);
        RECT box = {left,top,left+width/2-8,top+preview_height};
        int id = i ? PICK_CAMPAIGN : PICK_CLASSIC;
        struct slot_preview *slot = &slots[i];
        const char *caption = i && !profile_ok ? "Profile unavailable" :
            !slot->occupied ? "New Game" : slot->readable ? NULL : "Resume Game";
        button(dc, id, box, caption);
        if (!caption) thumbnail(dc, box, slot);
        box.top = box.bottom + 5;
        box.bottom = box.top + 34;
        label(dc, box, i ? "Campaign" : "Classic", foreground, 26);
        if (i && profile_ok) {
            OffsetRect(&box, 0, 30);
            label(dc, box, gold, RGB(255,211,82), 18);
            if (!slot->occupied) {
                OffsetRect(&box, 0, 40);
                button(dc, PICK_SHOP, box, "Purchase Perks");
            }
        }
    }
}

static int hit(POINT p)
{
    for (int i = PICK_CLASSIC; i <= PICK_BACK; ++i)
        if (enabled[i] && PtInRect(&buttons[i], p)) return i;
    return 0;
}

int mode_picker_input(HWND hwnd, UINT message, WPARAM key, LPARAM data)
{
    if (message == WM_MOUSEMOVE || message == WM_LBUTTONUP) {
        POINT p = {GET_X_LPARAM(data), GET_Y_LPARAM(data)};
        int id = hit(p);
        if (id && message == WM_LBUTTONUP) result = id;
        if (id && focus != id) { focus = id; InvalidateRect(hwnd, NULL, FALSE); }
        return 1;
    }
    if (message == WM_LBUTTONDOWN || message == WM_CHAR || message == WM_MOUSEWHEEL) return 1;
    if (message == WM_CLOSE) { result = PICK_EXIT; return 1; }
    if (message != WM_KEYDOWN) return 0;
    if (key == VK_ESCAPE) result = shopping ? PICK_BACK : PICK_EXIT;
    if (key == VK_RETURN || key == VK_SPACE) result = focus;
    if (key == VK_TAB || key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN) {
        int reverse = key == VK_LEFT || key == VK_UP || (key == VK_TAB && GetKeyState(VK_SHIFT) < 0);
        do { focus = 1 + (focus - 1 + (reverse ? PICK_BACK-1 : 1)) % PICK_BACK; } while (!enabled[focus]);
        InvalidateRect(hwnd, NULL, FALSE);
    }
    return 1;
}

int run_mode_picker(const char *classic, const char *campaign, int available, int live,
                    int gold, int health, int food, int shop)
{
    shopping = shop; balance = gold; profile_ok = available; hp_rank = health; food_rank = food;
    for (int i = 0; i < 2; ++i) {
        const char *path = i ? campaign : classic;
        slots[i].occupied = (!i || live) && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
        FILE *fp = slots[i].occupied ? fopen(path, "rb") : NULL;
        struct checkpoint cp;
        if (fp && checkpoint_open(fp, &cp) && cp.frame && !fseek(fp, cp.frame, SEEK_SET)) {
            slots[i].frame = malloc(frame_bytes);
            if (slots[i].frame && fread(slots[i].frame, 1, frame_bytes, fp) != frame_bytes) {
                free(slots[i].frame);
                slots[i].frame = NULL;
            }
        }
        if (fp) fclose(fp);
        slots[i].readable = slots[i].frame || (slots[i].occupied && read_mode_preview(path, slots[i].cells, rows, cols));
    }
    ZeroMemory(buttons, sizeof buttons);
    enabled[PICK_CLASSIC] = !shop;
    enabled[PICK_CAMPAIGN] = !shop && available;
    enabled[PICK_SHOP] = !shop && available && !slots[1].occupied;
    enabled[PICK_HEALTH] = shop && health < 3 && gold >= 100*(health+1);
    enabled[PICK_FOOD] = shop && food < 3 && gold >= 75*(food+1);
    enabled[PICK_BACK] = shop;
    focus = !shop ? PICK_CLASSIC : enabled[PICK_HEALTH] ? PICK_HEALTH : enabled[PICK_FOOD] ? PICK_FOOD : PICK_BACK;
    active = 1;
    result = -1;
    HWND hwnd = mode_picker_window();
    InvalidateRect(hwnd, NULL, FALSE);
    UpdateWindow(hwnd);
    MSG msg;
    while (result < 0 && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message != WM_KEYDOWN) TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    for (int i = 0; i < 2; ++i) {
        free(slots[i].frame);
        slots[i].frame = NULL;
    }
    active = 0;
    InvalidateRect(hwnd, NULL, FALSE);
    return result < 0 ? PICK_EXIT : result;
}
