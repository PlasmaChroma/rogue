#ifndef ROGUE_CHECKPOINT_H
#define ROGUE_CHECKPOINT_H
#include <stdio.h>
#include <stdint.h>

struct checkpoint {
    long game, game_end, preview;
    uint32_t preview_size;
    char swap;
};
/* Legacy files return success with game == 0. Leaves the stream at game data. */
int checkpoint_open(FILE *fp, struct checkpoint *out);
long checkpoint_begin(FILE *fp, char swap);
int checkpoint_finish(FILE *fp, long game);
#endif
