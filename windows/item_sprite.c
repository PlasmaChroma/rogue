#define WIN32_LEAN_AND_MEAN
#include "render_internal.h"
#include "item_icons.h"

void draw_item_sprite(HDC dc, int left, int top, int size, int icon, COLORREF color)
{
    int r = GetRValue(color), g = GetGValue(color), b = GetBValue(color);
    COLORREF shades[] = {
        RGB(2 * r / 5, 2 * g / 5, 2 * b / 5),
        RGB(2 * r / 3, 2 * g / 3, 2 * b / 3),
        color,
        RGB((3 * r + 255) / 4, (3 * g + 255) / 4, (3 * b + 255) / 4),
        RGB((r + 510) / 3, (g + 510) / 3, (b + 510) / 3)
    };
    static const COLORREF mace_shades[] = {
        RGB(35, 40, 48), RGB(62, 77, 92), RGB(106, 129, 147),
        RGB(167, 194, 209), RGB(238, 249, 252), RGB(99, 60, 43), RGB(174, 119, 78)
    };
    const COLORREF *palette = icon == display_mace_icon ? mace_shades : shades;
    // Sample each output pixel at its center to keep the indexed colors sharp.
    int source[item_icon_pixels];
    for (int i = 0; i < size; ++i)
        source[i] = (2 * i + 1) * item_icon_pixels / (2 * size);

    for (size_t i = 0; i < sizeof(inventory_icons) / sizeof(inventory_icons[0]); ++i) {
        if (inventory_icons[i].icon != icon)
            continue;
        HBRUSH brush = (HBRUSH)GetStockObject(DC_BRUSH);
        COLORREF old_color = GetDCBrushColor(dc);
        for (int y = 0; y < size; ++y) {
            const char *pixels = inventory_icons[i].pixels[source[y]];
            for (int x = 0; x < size;) {
                char pixel = pixels[source[x]];
                int end = x + 1;
                while (end < size && pixels[source[end]] == pixel)
                    ++end;
                if (pixel != '.') {
                    RECT run = {left + x, top + y, left + end, top + y + 1};
                    SetDCBrushColor(dc, palette[pixel - '1']);
                    FillRect(dc, &run, brush);
                }
                x = end;
            }
        }
        SetDCBrushColor(dc, old_color);
        return;
    }
}
