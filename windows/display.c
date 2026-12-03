#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "display.h"
#include "../console.h"

#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static HWND window;
static const chtype *frame;
static int rows, cols;
static int cursor_row, cursor_col, cursor_visible;
static int pending_key = ERR;
static int console_visible, console_prompt_active;
enum { console_width = 80, console_height = 24 };
static char console_lines[console_height - 1][console_width];
static int console_col, console_row;
static const char *console_header;
enum { history_capacity = 256 };
static char history[history_capacity][console_width];
static int history_next, history_count, history_top;
static char system_message[512] = "[SYSTEM] ";
static size_t system_length = sizeof("[SYSTEM] ") - 1;
static const char history_title[] =
    " Message history   |   Up/Down, PgUp/PgDn to scroll   |   ` or Esc to return";

static const COLORREF background = RGB(18, 24, 25);
static const COLORREF foreground = RGB(212, 227, 210);
static const COLORREF highlight = RGB(237, 188, 104);

static void append_history(const char *message, size_t remaining)
{
    while (remaining > 0) {
        size_t length = remaining < console_width ? remaining : console_width;
        memset(history[history_next], 0, console_width);
        memcpy(history[history_next], message, length);
        history_next = (history_next + 1) % history_capacity;
        if (history_count < history_capacity)
            ++history_count;
        message += length;
        remaining -= length;
    }
}

static void flush_system_message(void)
{
    size_t prefix_length = sizeof("[SYSTEM] ") - 1;
    if (system_length > prefix_length)
        append_history(system_message, system_length);
    system_length = prefix_length;
}

int rogue_putchar(int ch)
{
    if (ch == '\n' || system_length == sizeof(system_message))
        flush_system_message();
    if (ch != '\n' && ch != '\r')
        system_message[system_length++] = (char)ch;

    if (ch == '\n' || console_col == console_width) {
        if (console_row == console_height - 2) {
            memmove(console_lines, console_lines + 1,
                    sizeof(console_lines) - sizeof(console_lines[0]));
            memset(console_lines[console_row], 0, sizeof(console_lines[0]));
        } else {
            ++console_row;
        }
        console_col = 0;
    }
    if (ch != '\n' && ch != '\r')
        console_lines[console_row][console_col++] = (char)ch;
    return ch;
}

int rogue_printf(const char *format, ...)
{
    char text[512];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (length < 0)
        return length;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        rogue_putchar(*p);
    return length;
}

void rogue_record_message(const char *message)
{
    flush_system_message();
    append_history(message, strlen(message));
}

static int history_last_page(void)
{
    int first = history_count - (rows - 1);
    return first > 0 ? first : 0;
}

static chtype console_cell(int row, int col)
{
    const char *header = console_prompt_active ? console_header : history_title;
    if (row == 0) {
        unsigned char ch = col < (int)strlen(header) ? header[col] : ' ';
        return ch | A_STANDOUT;
    }
    const char *line = NULL;
    if (console_prompt_active && row < console_height)
        line = console_lines[row - 1];
    else if (!console_prompt_active) {
        int index = history_top + row - 1;
        if (index < history_count) {
            int oldest = history_next + history_capacity - history_count;
            line = history[(oldest + index) % history_capacity];
        } else if (row == 1 && history_count == 0) {
            static const char empty[console_width] = " No messages yet.";
            line = empty;
        }
    }
    return line && col < console_width && line[col] ? (unsigned char)line[col] : ' ';
}

static void show_console(HWND hwnd, int visible)
{
    console_visible = visible;
    InvalidateRect(hwnd, NULL, FALSE);
    UpdateWindow(hwnd);
}

static void scroll_history(HWND hwnd, int key)
{
    int top = history_top;
    int last = history_last_page();
    switch (key) {
    case KEY_UP:    --top; break;
    case KEY_DOWN:  ++top; break;
    case KEY_PPAGE: top -= rows - 1; break;
    case KEY_NPAGE: top += rows - 1; break;
    case KEY_HOME:  top = 0; break;
    case KEY_END:   top = last; break;
    default: return;
    }
    if (top < 0)
        top = 0;
    if (top > last)
        top = last;
    if (top != history_top) {
        history_top = top;
        show_console(hwnd, 1);
    }
}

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
            chtype cell = console_visible ? console_cell(row, col) : frame[row * cols + col];
            RECT bounds = { left + col * width, top + row * height,
                            left + (col + 1) * width, top + (row + 1) * height };
            if (cell != ' ')
                draw_cell(dc, bounds, baseline, cell);
            if (!console_visible && cursor_visible && cursor_row == row && cursor_col == col) {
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
        if (console_visible && !console_prompt_active)
            scroll_history(hwnd, direction);
        else if (!console_visible && direction != ERR)
            pending_key = direction;
        return 0;
    }
    case WM_CHAR:
        if (key == '`') {
            if (!console_prompt_active && !(data & (1L << 30))) {
                if (!console_visible) {
                    flush_system_message();
                    history_top = history_last_page();
                }
                show_console(hwnd, !console_visible);
            }
            return 0;
        }
        if (console_visible && !console_prompt_active) {
            if (key == 27)
                show_console(hwnd, 0);
            return 0;
        }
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
    console_visible = 0;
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
            int was_visible = console_visible;
            DispatchMessageW(&message);
            if (was_visible != console_visible)
                start = GetTickCount();
        } else {
            DWORD elapsed = GetTickCount() - start;
            int timed = timeout_ms && !console_visible;
            if (timed && elapsed >= (DWORD)timeout_ms)
                return ERR;
            DWORD wait = timed ? (DWORD)timeout_ms - elapsed : INFINITE;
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

int rogue_console_prompt(const char *prompt)
{
    static const chtype empty_frame[console_width * console_height] = {0};
    int temporary = window == NULL;
    if (temporary)
        display_open(console_height, console_width, empty_frame);
    int was_visible = console_visible;
    console_header = prompt;
    console_prompt_active = 1;
    show_console(window, 1);
    int key = display_key(0);
    console_prompt_active = 0;
    console_header = NULL;
    if (temporary)
        display_close();
    else
        show_console(window, was_visible);
    return key;
}

extern int main(int argc, char **argv, char **envp);

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show)
{
    (void)instance;
    (void)previous;
    (void)command;
    (void)show;
    return main(__argc, __argv, _environ);
}
