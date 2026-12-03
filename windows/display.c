#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "display.h"

#include <limits.h>
#include <stdlib.h>

static HWND window;
static const chtype *frame;
static int rows, cols;
static int cursor_row, cursor_col, cursor_visible;
static int pending_key = ERR;

static const COLORREF background = RGB(18, 24, 25);
static const COLORREF foreground = RGB(212, 227, 210);
static const COLORREF highlight = RGB(237, 188, 104);

static void draw_cell(HDC dc, RECT bounds, int baseline, chtype cell)
{
    WCHAR glyph = (WCHAR)(cell & A_CHARTEXT);
    int standout_cell = (cell & A_STANDOUT) != 0;
    SetTextColor(dc, standout_cell ? background : foreground);
    SetBkColor(dc, standout_cell ? highlight : background);
    ExtTextOutW(dc, bounds.left, bounds.top + baseline, ETO_OPAQUE | ETO_CLIPPED,
                &bounds, &glyph, 1, NULL);
}

static void paint(HWND hwnd)
{
    PAINTSTRUCT paint_info;
    RECT client;
    HDC target = BeginPaint(hwnd, &paint_info);
    GetClientRect(hwnd, &client);
    if (client.right <= 0 || client.bottom <= 0) {
        EndPaint(hwnd, &paint_info);
        return;
    }

    HDC buffer = CreateCompatibleDC(target);
    HBITMAP bitmap = buffer ?
        CreateCompatibleBitmap(target, client.right, client.bottom) : NULL;
    HGDIOBJ old_bitmap = bitmap ? SelectObject(buffer, bitmap) : NULL;
    HDC dc = old_bitmap ? buffer : target;
    int width = client.right / cols;
    int height = client.bottom / rows;
    int left = (client.right - width * cols) / 2;
    int top = (client.bottom - height * rows) / 2;
    HBRUSH brush = CreateSolidBrush(background);
    FillRect(dc, &client, brush);
    DeleteObject(brush);

    // A positive GDI height includes the font's internal leading.
    HFONT font = CreateFontW(height - 4, width, 0, 0, FW_NORMAL, FALSE, FALSE,
                            FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            FIXED_PITCH | FF_MODERN, L"Consolas");
    HGDIOBJ old_font = font ? SelectObject(dc, font) : NULL;
    TEXTMETRICW metrics = {0};
    GetTextMetricsW(dc, &metrics);
    int baseline = (height - metrics.tmHeight) / 2 + metrics.tmAscent;
    UINT old_alignment = SetTextAlign(dc, TA_LEFT | TA_BASELINE | TA_NOUPDATECP);
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            chtype cell = frame[row * cols + col];
            RECT bounds = { left + col * width, top + row * height,
                            left + (col + 1) * width, top + (row + 1) * height };
            if (cell != ' ')
                draw_cell(dc, bounds, baseline, cell);
            if (cursor_visible && cursor_row == row && cursor_col == col) {
                bounds.top = bounds.bottom - 2;
                HBRUSH cursor = CreateSolidBrush(highlight);
                FillRect(dc, &bounds, cursor);
                DeleteObject(cursor);
            }
        }
    }
    SetTextAlign(dc, old_alignment);
    if (old_font)
        SelectObject(dc, old_font);
    if (font)
        DeleteObject(font);
    if (old_bitmap) {
        BitBlt(target, 0, 0, client.right, client.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, old_bitmap);
    }
    if (bitmap)
        DeleteObject(bitmap);
    if (buffer)
        DeleteDC(buffer);
    EndPaint(hwnd, &paint_info);
}

static int movement_key(WPARAM key)
{
    switch (key) {
    case VK_LEFT: return KEY_LEFT;
    case VK_RIGHT: return KEY_RIGHT;
    case VK_UP: return KEY_UP;
    case VK_DOWN: return KEY_DOWN;
    case VK_HOME: return KEY_HOME;
    case VK_END: return KEY_END;
    case VK_PRIOR: return KEY_PPAGE;
    case VK_NEXT: return KEY_NPAGE;
    case VK_CLEAR: return '.';
    default: return ERR;
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM key, LPARAM data)
{
    switch (message) {
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *limits = (MINMAXINFO *)data;
        RECT minimum = {0, 0, cols * 7, rows * 13};
        AdjustWindowRect(&minimum, WS_OVERLAPPEDWINDOW, FALSE);
        limits->ptMinTrackSize.x = minimum.right - minimum.left;
        limits->ptMinTrackSize.y = minimum.bottom - minimum.top;
        return 0;
    }
    case WM_KEYDOWN: {
        int direction = movement_key(key);
        if (direction != ERR)
            pending_key = direction;
        return 0;
    }
    case WM_CHAR:
        if (key > 0 && key <= 255)
            pending_key = (int)key;
        return 0;
    case WM_CLOSE:
        if (MessageBoxW(hwnd, L"Close Rogue? Unsaved progress will be lost.",
                        L"Rogue", MB_OKCANCEL | MB_ICONQUESTION) == IDOK)
            exit(EXIT_SUCCESS);
        return 0;
    }
    return DefWindowProcW(hwnd, message, key, data);
}

void display_open(int row_count, int col_count, const chtype *cells)
{
    if (window)
        return;
    rows = row_count;
    cols = col_count;
    frame = cells;
    pending_key = ERR;
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW type = {0};
    type.style = CS_HREDRAW | CS_VREDRAW;
    type.lpfnWndProc = window_proc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    type.lpszClassName = L"RogueCellDisplay";
    RegisterClassW(&type);

    RECT size = {0, 0, cols * 10, rows * 24};
    AdjustWindowRect(&size, WS_OVERLAPPEDWINDOW, FALSE);
    window = CreateWindowW(type.lpszClassName, L"Rogue", WS_OVERLAPPEDWINDOW,
                           CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left,
                           size.bottom - size.top, NULL, NULL, instance, NULL);
    if (window == NULL) {
        fputs("Could not open the Rogue window.\n", stderr);
        exit(EXIT_FAILURE);
    }
    ShowWindow(window, SW_SHOWNORMAL);
}

void display_present(int row, int col, int show_cursor)
{
    cursor_row = row;
    cursor_col = col;
    cursor_visible = show_cursor;
    InvalidateRect(window, NULL, FALSE);
    UpdateWindow(window);
}

void display_close(void)
{
    if (window) {
        DestroyWindow(window);
        window = NULL;
    }
}

int display_key(int timeout_ms)
{
    DWORD start = GetTickCount();
    while (pending_key == ERR) {
        MSG message;
        if (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT)
                exit(EXIT_SUCCESS);
            TranslateMessage(&message);
            DispatchMessageW(&message);
        } else {
            DWORD elapsed = GetTickCount() - start;
            if (timeout_ms && elapsed >= (DWORD)timeout_ms)
                return ERR;
            DWORD wait = timeout_ms ? (DWORD)timeout_ms - elapsed : INFINITE;
            if (MsgWaitForMultipleObjects(0, NULL, FALSE, wait, QS_ALLINPUT) != WAIT_OBJECT_0)
                return ERR;
        }
    }
    int key = pending_key;
    pending_key = ERR;
    return key;
}

void display_flush_keys(void)
{
    MSG message;
    pending_key = ERR;
    while (PeekMessageW(&message, window, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE))
        ;
}
