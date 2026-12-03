#ifndef ROGUE_CHECKPOINT_H
#define ROGUE_CHECKPOINT_H
#include <stdio.h>
#include <stdint.h>

/* FRM1 is a fixed-size, top-down 24-bit BGR image. Rows are DWORD aligned. */
enum { frame_width = 880, frame_height = 500, frame_bytes = frame_width * frame_height * 3 };
int screen_capture_frame(unsigned char *pixels);

struct checkpoint {
    long game, game_end, preview, frame;
    uint32_t preview_size;
    char swap;
};
/* Legacy files return success with game == 0. Leaves the stream at game data. */
int checkpoint_open(FILE *fp, struct checkpoint *out);
long checkpoint_begin(FILE *fp, char swap);
int checkpoint_finish(FILE *fp, long game);
#endif
