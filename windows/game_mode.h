#ifndef ROGUE_GAME_MODE_H
#define ROGUE_GAME_MODE_H

#define ROGUE_SWAP_SAVE_TAG "TAB1"

enum game_mode { MODE_NONE, MODE_CLASSIC, MODE_CAMPAIGN };
extern enum game_mode selected_mode;
const char *score_mode_name(void);
int choose_game_mode(const char *folder, char *slot, size_t size);
int campaign_health_bonus(void);
int campaign_food_bonus(void);
int campaign_ration_bonus(void);
int food_perk_rations(int rank);
void finish_mode_run(const char *slot, int gold);
#endif
