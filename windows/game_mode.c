#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <limits.h>
#include <errno.h>
#include <io.h>
#include "game_mode.h"
#include "../food.h"
#include "mode_picker.h"
#include "curses.h"
#ifdef ROGUE_SOUND
#include "sound.h"
#endif

enum game_mode selected_mode;
static char profile_path[1024];
static struct profile { int bank, health, food, active; } camp;

int perk_price(int action, int rank)
{
    return (action == PICK_HEALTH ? 100 : 75) * (rank + 1);
}

static int load_profile(const char *slot)
{
    FILE *fp = fopen(profile_path, "r");
    camp = (struct profile){0};
    if (!fp) return errno == ENOENT && GetFileAttributesA(slot) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND;
    struct profile p;
    char extra;
    int fields = fscanf(fp, "Campaign1 %d %d %d %d %c", &p.bank, &p.health, &p.food, &p.active, &extra);
    fclose(fp);
    if (fields != 4 || p.bank < 0 || p.health < 0 || p.health > perk_max_rank ||
        p.food < 0 || p.food > perk_max_rank || (p.active != 0 && p.active != 1))
        return 0;
    camp = p;
    return 1;
}

/* One atomic record covers both the wallet and the run's settlement. */
static int store_profile(HWND owner, struct profile p)
{
    char tmp[sizeof profile_path + 5];
    snprintf(tmp, sizeof tmp, "%s.tmp", profile_path);
    FILE *fp = fopen(tmp, "wb");
    if (fp) {
        int ok = fprintf(fp, "Campaign1 %d %d %d %d\n", p.bank, p.health, p.food, p.active) > 0;
        ok = ok && fflush(fp) == 0 && _commit(_fileno(fp)) == 0;
        if (fclose(fp) == 0 && ok &&
            MoveFileExA(tmp, profile_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            camp = p;
            return 1;
        }
        DeleteFileA(tmp);
    }
    MessageBoxA(owner, "Could not save the campaign bank and perks.", "Rogue", MB_ICONERROR);
    return 0;
}

static int retire_slot(const char *slot)
{
    DWORD attrs = GetFileAttributesA(slot);
    if (attrs == INVALID_FILE_ATTRIBUTES) return GetLastError() == ERROR_FILE_NOT_FOUND;
    if (attrs & FILE_ATTRIBUTE_READONLY)
        SetFileAttributesA(slot, attrs & ~FILE_ATTRIBUTE_READONLY);
    return DeleteFileA(slot) != 0;
}

int choose_game_mode(const char *folder, char *slot, size_t size)
{
    char classic[1024], campaign_path[1024];
    if (snprintf(classic, sizeof classic, "%srogue.save", folder) >= (int)sizeof classic ||
        snprintf(campaign_path, sizeof campaign_path, "%scampaign.save", folder) >= (int)sizeof campaign_path ||
        snprintf(profile_path, sizeof profile_path, "%scampaign-bank.ini", folder) >= (int)sizeof profile_path)
        return 0;
    int available = load_profile(campaign_path);
    initscr();
    int shop = 0;
    for (;;) {
        int id = run_mode_picker(classic, campaign_path, available, camp.active, camp.bank,
                                 camp.health, camp.food, shop);
        if (id == PICK_EXIT) return 0;
        if (id == PICK_SHOP || id == PICK_BACK) {
            shop = id == PICK_SHOP;
            continue;
        }
        if (id == PICK_HEALTH || id == PICK_FOOD) {
            struct profile next = camp;
            int *rank = id == PICK_HEALTH ? &next.health : &next.food;
            int cost = perk_price(id, *rank);
            if (*rank < perk_max_rank && next.bank >= cost) {
                next.bank -= cost;
                ++*rank;
                if (!store_profile(mode_picker_window(), next)) continue;
#ifdef ROGUE_SOUND
                snd_play(SND_LEVEL_UP);
#endif
            }
            continue;
        }
        int campaign = id == PICK_CAMPAIGN;
        if (snprintf(slot, size, "%s", campaign ? campaign_path : classic) >= (int)size)
            return 0;
        if (campaign) {
            if (!camp.active) {
                /* Recover a completed settlement if shutdown preceded slot removal. */
                if (!retire_slot(slot)) {
                    MessageBoxA(NULL, "Could not retire the previous campaign save.", "Rogue", MB_ICONERROR);
                    return 0;
                }
                struct profile next = camp;
                next.active = 1;
                if (!store_profile(NULL, next)) return 0;
            }
        }
        selected_mode = campaign ? MODE_CAMPAIGN : MODE_CLASSIC;
        return 1;
    }
}

int campaign_health_bonus(void) { return selected_mode == MODE_CAMPAIGN ? camp.health : 0; }
enum { starting_food_step = 200 };

int food_perk_rations(int rank)
{
    int full_steps = (STOMACHSIZE - HUNGERTIME) / starting_food_step;
    return max(0, rank - full_steps);
}

int campaign_ration_bonus(void)
{
    return selected_mode == MODE_CAMPAIGN ? food_perk_rations(camp.food) : 0;
}

int campaign_food_bonus(void)
{
    return selected_mode == MODE_CAMPAIGN ?
        starting_food_step * (camp.food - food_perk_rations(camp.food)) : 0;
}

void finish_mode_run(const char *slot, int gold)
{
    if (selected_mode == MODE_NONE) return;
    if (selected_mode == MODE_CAMPAIGN) {
        struct profile next = camp;
        next.bank += min(max(gold, 0), INT_MAX - next.bank);
        next.active = 0;
        if (!store_profile(NULL, next)) return;
    }
    if (!retire_slot(slot))
        MessageBoxA(NULL, "Could not retire the completed run's checkpoint.", "Rogue", MB_ICONERROR);
    selected_mode = MODE_NONE;
}
