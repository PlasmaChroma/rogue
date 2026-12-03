#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "windows/render_internal.h"
#include "rogue.h"
#include "windows/mode_picker.h"
#include "windows/checkpoint.h"
#undef main
extern char version[];

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #condition); return 1; \
} } while (0)

static int motion_check(void)
{
    struct actor_motion idle = next_motion(NULL, 4, 5, 100);
    struct actor_motion step = next_motion(&idle, 4, 6, 100);
    struct actor_motion same = next_motion(&step, 4, 6, 110);
    struct actor_motion turn = next_motion(&same, 5, 6, 100 + step.duration / 2);
    CHECK(same.start == step.start && same.duration == step.duration);
    CHECK(turn.from_col > 5.45 && turn.from_col < 5.55 && turn.from_row == 4);
    CHECK(turn.duration > 0 && turn.duration < step.duration);
    struct actor_motion at_rest = next_motion(&turn, 5, 7, turn.start + turn.duration);
    CHECK(at_rest.from_row == 5 && at_rest.from_col == 6);
    CHECK(next_motion(&turn, 15, 20, 130).duration == 0);
    return 0;
}

static int save_check(int restore_name)
{
    char dir[96], header[MAXSTR];
    snprintf(dir, sizeof dir, "rogue-check-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
    CHECK(_mkdir(dir) == 0 && _chdir(dir) == 0);
    strcpy(home, ".\\");
    strcpy(file_name, "initial.save");
    selected_mode = MODE_CLASSIC;
    CHECK(!prepare_close_save());
    strcpy(file_name, "rogue.save");
    strcpy(whoami, "Dragon King Leviathan");
    save_opts_file();
    strcpy(whoami, "Old save name");
    stdscr = newwin(LINES, COLS, 0, 0);
    CHECK(stdscr != NULL);
    init_materials();
    mvwaddch(stdscr, 5, 17, '@');
    checkpoint_turn(TRUE);
    unsigned char preview[24 * 80];
    CHECK(read_mode_preview(file_name, preview, 24, 80) && preview[5*80+17] == '@');
    struct checkpoint checkpoint;
    FILE *sample = tmpfile();
    CHECK(sample != NULL);
    long game = checkpoint_begin(sample, 'b');
    CHECK(game > 0 && fputc(42, sample) != EOF && checkpoint_finish(sample, game));
    unsigned char extension[] = {'T','E','S','T',1,0,0,0,99};
    CHECK(fwrite(extension, 1, sizeof extension, sample) == sizeof extension);
    rewind(sample);
    CHECK(checkpoint_open(sample, &checkpoint) && checkpoint.swap == 'b' && fgetc(sample) == 42);
    CHECK(fseek(sample, 0, SEEK_END) == 0 && fputc('X', sample) != EOF);
    rewind(sample);
    CHECK(!checkpoint_open(sample, &checkpoint));
    fclose(sample);
    FILE *with_swap = fopen("legacy.save", "wb");
    char dimensions[80] = "24 x 80";
    CHECK(with_swap && encwrite(version, strlen(version)+1, with_swap) == strlen(version)+1 &&
          encwrite(dimensions, sizeof dimensions, with_swap) == sizeof dimensions &&
          rs_save_file(with_swap) == 0);
    char trailer[] = ROGUE_SWAP_SAVE_TAG "b";
    CHECK(with_swap && encwrite(trailer, sizeof trailer - 1, with_swap) == sizeof trailer - 1);
    CHECK(fclose(with_swap) == 0);
    CHECK(read_mode_preview(file_name, preview, 24, 80) && preview[5*80+17] == '@');
    CHECK(read_mode_preview("legacy.save", preview, 24, 80) && preview[5*80+17] == '@');
    CHECK(remove("legacy.save") == 0);
    CHECK(GetFileAttributesA("initial.save") == INVALID_FILE_ATTRIBUTES);
    purse = 1234;
    for (int i = 0; i < 99; ++i) checkpoint_turn(FALSE);
    FILE *before = fopen("rogue.save", "rb");
    CHECK(before && checkpoint_open(before, &checkpoint) && checkpoint.game);
    size_t len0 = strlen(version) + 1;
    CHECK(encread(header, len0, before) == len0 && encread(header, 80, before) == 80);
    CHECK(rs_restore_file(before) == 0 && purse != 1234);
    fclose(before);
    purse = 1234;
    checkpoint_turn(FALSE);
    FILE *fp = fopen("rogue.save", "rb");
    CHECK(fp && checkpoint_open(fp, &checkpoint) && checkpoint.game);
    {
        size_t len = strlen(version) + 1;
        CHECK(encread(header, len, fp) == len && strcmp(header, version) == 0);
        CHECK(encread(header, 80, fp) == 80);
        strcpy(whoami, "Fresh process");
        CHECK(rs_restore_file(fp) == 0 && purse == 1234 && strcmp(whoami, "Old save name") == 0);

        char env[] = "file=other.save";
        apply_play_options(env);
        CHECK(strcmp(whoami, "Dragon King Leviathan") == 0);
        CHECK(strcmp(file_name, "rogue.save") == 0);
        save_opts_file();
        load_opts_file(TRUE);
        CHECK(strcmp(file_name, "rogue.save") == 0);
    }
    fclose(fp);
    HANDLE lock = CreateFileA("rogue.save", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(lock != INVALID_HANDLE_VALUE && save_on_close() != NULL);
    CloseHandle(lock);
    CHECK(save_on_close() == NULL);
    finish_mode_run(file_name, purse);
    CHECK(!prepare_close_save() && remove("rogue-options.ini") == 0);
    CHECK(_chdir("..") == 0 && _rmdir(dir) == 0);
    return 0;
}

static int picker_check(void)
{
    char dir[96], slot[96];
    snprintf(dir, sizeof dir, "rogue-picker-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
    CHECK(_mkdir(dir) == 0 && _chdir(dir) == 0);
    FILE *fp = fopen("campaign-bank.ini", "w");
    CHECK(fp && fputs("Campaign1 150 0 0 0", fp) >= 0 && fclose(fp) == 0);
    initscr();
    /* A change to HP must change the saved sidebar pixels. */
    max_hp = pstats.s_hpt = 12;
    unsigned char *full = malloc(frame_bytes), *hurt = malloc(frame_bytes);
    CHECK(full && hurt && screen_capture_frame(full));
    pstats.s_hpt = 3;
    CHECK(screen_capture_frame(hurt));
    int changed = 0;
    for (int y = 0; y < frame_height; ++y)
        changed |= memcmp(full + y * frame_width * 3, hurt + y * frame_width * 3, 200 * 3) != 0;
    CHECK(changed);
    free(full);
    free(hurt);
    init_materials();
    strcpy(file_name, "rogue.save");
    CHECK(save_on_close() == NULL);
    fp = fopen(file_name, "rb");
    struct checkpoint cp;
    CHECK(fp && checkpoint_open(fp, &cp) && cp.frame);
    fclose(fp);
    HWND hwnd = mode_picker_window();
    /* Choose Purchase Perks, buy HP, go back, then start Campaign. */
    int keys[] = {VK_RIGHT, VK_DOWN, VK_RETURN, VK_RETURN, VK_ESCAPE, VK_RIGHT, VK_RETURN};
    for (size_t i = 0; i < sizeof keys / sizeof *keys; ++i)
        CHECK(PostMessageW(hwnd, WM_KEYDOWN, keys[i], 0));
    CHECK(choose_game_mode("", slot, sizeof slot) && !strcmp(slot, "campaign.save"));
    CHECK(mode_picker_window() == hwnd && campaign_health_bonus() == 2);
    fp = fopen("campaign-bank.ini", "r");
    int gold, hp, food, live;
    CHECK(fp && fscanf(fp, "Campaign1 %d %d %d %d", &gold, &hp, &food, &live) == 4);
    CHECK(gold == 50 && hp == 1 && food == 0 && live == 1);
    fclose(fp);
    CHECK(remove("rogue.save") == 0);
    endwin();
    CHECK(remove("campaign-bank.ini") == 0 && _chdir("..") == 0 && _rmdir(dir) == 0);
    return 0;
}

static int direction_arrow_check(void)
{
    initscr();
    hero.y = 10;
    hero.x = 30;
    struct display_status hud = {.hp = 12, .hp_limit = 12, .level = 1};
    display_present(0, 0, 0, hero.y, hero.x, &hud);
    HWND hwnd = mode_picker_window();
    RECT client;
    GetClientRect(hwnd, &client);
    int w = client.right / (COLS + sidebar_columns), h = client.bottom / (LINES + 1);
    int left = (client.right - COLS*w + sidebar_columns*w) / 2;
    int top = (client.bottom - (LINES+1)*h) / 2;
    rogue_set_direction_input(1);
    UpdateWindow(hwnd);
    const char keys[] = "ykuh.lbjn";
    for (int i = 0; i < 9; ++i) {
        if (i == 4) continue;
        for (int distance = 1; distance <= 2; ++distance) {
            int x = left + (hero.x + distance * (i%3 - 1))*w + w/2;
            int y = top + (hero.y + distance * (i/3 - 1))*h + h/2;
            SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(x,y));
            CHECK(display_key(100) == keys[i]);
        }
    }
    rogue_set_direction_input(0);
    endwin();
    return 0;
}

static int sidebar_scroll_check(void)
{
    initscr();
    struct display_status hud = {.hp = 12, .hp_limit = 12, .level = 1,
                                 .item_count = display_pack_capacity, .sighting_count = 12};
    for (int i = 0; i < hud.sighting_count; ++i) hud.sightings[i].glyph = 'B';
    display_present(0, 0, 0, 10, 30, &hud);
    rogue_set_command_input(1);
    display_key(1);
    struct grid_layout grid = {300, 0, 10, 24};
    POINT first = {10, inventory_start_row * 20 + 1};
    POINT last = first;
    while (inventory_at(grid, last) >= 0) last.y += 20;
    int slots = (last.y - first.y) / 20;
    CHECK(slots > 0 && slots < hud.item_count);
    POINT seen = {10, last.y + 40};
    CHECK(seen.y + 7 * 20 - 1 <= action_footer(grid).top);
    scroll_sidebar(grid, first, 100);
    CHECK(inventory_at(grid, first) == hud.item_count - slots);
    scroll_sidebar(grid, seen, -3);
    CHECK(inventory_at(grid, first) == hud.item_count - slots && inventory_at(grid, seen) == -1);
    const int counts[] = {2, 0, 12};
    const int extra[] = {5, 9, 0};
    for (int i = 0; i < 3; ++i) {
        hud.sighting_count = counts[i];
        display_present(0, 0, 0, 10, 30, &hud);
        int expected = min(hud.item_count, slots + extra[i]);
        scroll_sidebar(grid, first, -100);
        POINT bottom = {first.x, first.y + (expected - 1) * 20};
        CHECK(inventory_at(grid, bottom) == expected - 1);
        bottom.y += 20;
        CHECK(inventory_at(grid, bottom) == -1);
    }
    endwin();
    return 0;
}

static int autosearch_check(void)
{
    max_hp = 12;
    pstats.s_hpt = 7;
    char option[] = "autosearch=23";
    parse_opts(option);
    CHECK(autosearch_count(0) == 23 && autosearch_count(5) == 5);
    pstats.s_hpt = max_hp;
    CHECK(autosearch_count(5) == 0 && autosearch_count(0) == 1);
    char invalid[] = "autosearch=256";
    parse_opts(invalid);
    CHECK(max_autosearch == 23);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 1;
    if (!strcmp(argv[1], "sidebar-scroll")) return sidebar_scroll_check();
    if (!strcmp(argv[1], "direction-arrows")) return direction_arrow_check();
    if (!strcmp(argv[1], "picker")) return picker_check();
    if (!strcmp(argv[1], "autosearch")) return autosearch_check();
    if (!strcmp(argv[1], "motion")) return motion_check();
    if (!strcmp(argv[1], "save-destination")) return save_check(0);
    if (!strcmp(argv[1], "restore-name")) return save_check(1);
    return 1;
}
