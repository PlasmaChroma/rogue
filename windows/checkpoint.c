#include "checkpoint.h"
#include "curses.h"
#include <string.h>
#include <stdlib.h>

/* On Windows uint32_t is little endian. Each section is a four-byte name,
 * a uint32_t payload length, and that many bytes. Unknown sections are skipped. */
static const char magic[] = "ROGUESAV";
static int section(FILE *fp, const char *name, uint32_t size)
{
    return fwrite(name, 1, 4, fp) == 4 && fwrite(&size, sizeof size, 1, fp) == 1;
}

long checkpoint_begin(FILE *fp, char swap)
{
    uint32_t version = 1, rows = LINES, cols = COLS;
    if (fwrite(magic, 1, 8, fp) != 8 || fwrite(&version, 4, 1, fp) != 1 ||
        !section(fp, "VIEW", 8 + rows * cols) ||
        fwrite(&rows, 4, 1, fp) != 1 || fwrite(&cols, 4, 1, fp) != 1)
        return -1;
    int y, x, ok = 1;
    getyx(stdscr, y, x);
    for (int row = 0; row < LINES && ok; ++row)
        for (int col = 0; col < COLS; ++col)
            if (fputc(mvwinch(stdscr, row, col) & A_CHARTEXT, fp) == EOF) {
                ok = 0;
                break;
            }
    wmove(stdscr, y, x);
    unsigned char *pixels = malloc(frame_bytes);
    if (pixels && screen_capture_frame(pixels))
        ok = ok && section(fp, "FRM1", frame_bytes) && fwrite(pixels, 1, frame_bytes, fp) == frame_bytes;
    free(pixels);
    if (!ok || (swap && (!section(fp, "SWAP", 1) || fputc(swap, fp) == EOF)) ||
        !section(fp, "GAME", 0))
        return -1;
    return ftell(fp);
}

int checkpoint_finish(FILE *fp, long game)
{
    long end = ftell(fp);
    if (end <= game || fseek(fp, game - 4, SEEK_SET)) return 0;
    uint32_t size = (uint32_t)(end - game);
    return fwrite(&size, 4, 1, fp) == 1 && fseek(fp, end, SEEK_SET) == 0;
}

int checkpoint_open(FILE *fp, struct checkpoint *out)
{
    char tag[8];
    uint32_t version, size;
    *out = (struct checkpoint){0};
    if (fread(tag, 1, 8, fp) != 8) return 0;
    if (memcmp(tag, magic, 8)) return fseek(fp, 0, SEEK_SET) == 0;
    if (fread(&version, 4, 1, fp) != 1 || version != 1 || fseek(fp, 0, SEEK_END)) return 0;
    long end = ftell(fp), pos = 12;
    while (pos < end) {
        if (end - pos < 8 || fseek(fp, pos, SEEK_SET) || fread(tag, 1, 4, fp) != 4 ||
            fread(&size, 4, 1, fp) != 1) return 0;
        pos += 8;
        if (size > (uint32_t)(end - pos)) return 0;
        if (!memcmp(tag, "GAME", 4)) {
            if (out->game || !size) return 0;
            out->game = pos;
            out->game_end = pos + (long)size;
        } else if (!memcmp(tag, "VIEW", 4)) {
            if (out->preview || size < 8) return 0;
            out->preview = pos;
            out->preview_size = size;
        } else if (!memcmp(tag, "FRM1", 4) && size == frame_bytes) {
            out->frame = pos;
        } else if (!memcmp(tag, "SWAP", 4)) {
            int slot = fgetc(fp);
            if (out->swap || size != 1 || slot < 'a' || slot > 'z') return 0;
            out->swap = (char)slot;
        }
        pos += (long)size;
    }
    return out->game && fseek(fp, out->game, SEEK_SET) == 0;
}
