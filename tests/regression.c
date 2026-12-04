#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "windows/render_internal.h"
#include "rogue.h"
#include "sound.h"
#include "score.h"
#include "windows/mode_picker.h"
#include "windows/checkpoint.h"
#undef main
extern char version[];

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #condition); return 1; \
} } while (0)

static int scoreboard_check(int campaign)
{
    char dir[96];
    snprintf(dir, sizeof dir, "rogue-scores-%lu", GetCurrentProcessId());
    CHECK(_mkdir(dir) == 0 && _chdir(dir) == 0);
    strcpy(home, ".\\");
    const char *other = campaign ? "rogue.scr" : "campaign.scr";
    FILE *fp = fopen(other, "wb");
    CHECK(fp && fputs("untouched", fp) >= 0 && fclose(fp) == 0);
    selected_mode = campaign ? MODE_CAMPAIGN : MODE_CLASSIC;
    open_score();
    CHECK(scoreboard && fgetc(scoreboard) == EOF);
    SCORE *entries = calloc(numscores, sizeof *entries);
    CHECK(entries);
    entries[0].sc_score = 789;
    strcpy(entries[0].sc_name, "Player");
    wr_score(entries);
    selected_mode = MODE_NONE; /* Settlement precedes the leaderboard display. */
    CHECK(!strcmp(score_mode_name(), campaign ? "Campaign" : "Classic"));
    entries[0].sc_score = 0;
    rd_score(entries);
    CHECK(entries[0].sc_score == 789);
    free(entries);
    fclose(scoreboard);
    scoreboard = NULL;
    fp = fopen(other, "rb");
    char sentinel[10] = {0};
    CHECK(fp && fread(sentinel, 1, 9, fp) == 9 && !strcmp(sentinel, "untouched") && fgetc(fp) == EOF);
    fclose(fp);
    CHECK(remove("rogue.scr") == 0 && remove("campaign.scr") == 0);
    CHECK(_chdir("..") == 0 && _rmdir(dir) == 0);
    return 0;
}

static int naming_check(void)
{
    struct obj_info info = {0};
    remember_item_effect(&info, NULL);
    CHECK(!info.oi_guess && !info.oi_know);
    remember_item_effect(&info, "glowing armor");
    CHECK(info.oi_guess && !strcmp(info.oi_guess, "glowing armor") && !info.oi_know);
    strcpy(info.oi_guess, "my label");
    remember_item_effect(&info, "armor shield");
    CHECK(!strcmp(info.oi_guess, "my label"));
    info.oi_know = TRUE;
    remember_item_effect(&info, NULL);
    CHECK(!info.oi_guess);
    return 0;
}

static int room_wall_check(void)
{
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bitmap = CreateBitmap(30, 45, 1, 1, NULL);
    CHECK(dc && bitmap);
    HGDIOBJ old = SelectObject(dc, bitmap);
    PatBlt(dc, 0, 0, 30, 45, BLACKNESS);
    const char *map[] = {"---", "|.|", "-+-"};
    COLORREF white = RGB(255,255,255);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            int glyph = map[y][x];
            if (glyph != '-' && glyph != '|') continue;
            RECT cell = {10*x, 15*y, 10*(x+1), 15*(y+1)};
            draw_room_wall(dc, cell, glyph, y ? map[y-1][x] : 0,
                y < 2 ? map[y+1][x] : 0, x ? map[y][x-1] : 0,
                x < 2 ? map[y][x+1] : 0, white);
        }
    }
    for (int x = 5; x <= 25; ++x) {
        CHECK(GetPixel(dc,x,7) == white);
        CHECK((GetPixel(dc,x,37) == white) == (x < 10 || x >= 20));
    }
    for (int y = 7; y <= 37; ++y)
        CHECK(GetPixel(dc,5,y) == white && GetPixel(dc,25,y) == white);
    CHECK(GetPixel(dc,4,7) == 0 && GetPixel(dc,25,38) == 0);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return 0;
}

static int music_style_check(void)
{
    char path[96];
    snprintf(path, sizeof path, "sound-settings-%lu.ini", GetCurrentProcessId());
    for (int style = 0; style < SND_STYLES; ++style) {
        snd_set_music_style(style);
        CHECK(snd_save_settings(path));
        snd_set_music_style((style + 1) % SND_STYLES);
        CHECK(snd_load_settings(path) && snd_get_music_style() == style);
    }
    CHECK(remove(path) == 0);
    return 0;
}

static int lamplight_check(void)
{
    initscr();
    hero.y = 10;
    hero.x = 20;
    max_hp = pstats.s_hpt = 12;
    for (int y = 9; y <= 11; ++y)
        for (int x = 19; x <= 21; ++x) chat(y, x) = FLOOR;
    CHECK(lamp_reaches(9,19) && !lamp_reaches(10,22));
    flat(10,21) |= F_PASS;
    CHECK(!lamp_reaches(10,21));
    chat(10,20) = DOOR;
    CHECK(lamp_reaches(10,21));
    chat(10,21) = '|';
    chat(9,20) = '-';
    flat(9,21) |= F_PASS;
    CHECK(!lamp_reaches(9,21));
    unsigned char *lit = malloc(frame_bytes), *blind = malloc(frame_bytes);
    CHECK(lit && blind && screen_capture_frame(lit));
    player.t_flags |= ISBLIND;
    CHECK(screen_capture_frame(blind));
    int w = frame_width / (COLS + sidebar_columns), h = frame_height / (LINES + 1);
    int left = (frame_width - COLS*w + sidebar_columns*w)/2;
    int top = (frame_height - (LINES+1)*h)/2;
    int west = 3*((top+hero.y*h+h/2)*frame_width + left+(hero.x-1)*w+w/2);
    int blocked = west + 3*(2*w - h*frame_width);
    CHECK(lit[west+2] > blind[west+2] && !memcmp(lit+blocked, blind+blocked, 3));
    free(lit);
    free(blind);
    endwin();
    return 0;
}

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

static int picker_check(int starting_rank)
{
    char dir[96], slot[96];
    snprintf(dir, sizeof dir, "rogue-picker-%lu-%llu", GetCurrentProcessId(), GetTickCount64());
    CHECK(_mkdir(dir) == 0 && _chdir(dir) == 0);
    FILE *fp = fopen("campaign-bank.ini", "w");
    CHECK(fp && fprintf(fp, "Campaign1 %d %d %d 0", 175*(starting_rank+1), starting_rank, starting_rank) > 0 && fclose(fp) == 0);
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
    /* Open the shop. Click a label, then each [+], then an unaffordable [+]. */
    int open_shop[] = {VK_RIGHT, VK_DOWN, VK_RETURN};
    for (size_t i = 0; i < sizeof open_shop / sizeof *open_shop; ++i)
        CHECK(PostMessageW(hwnd, WM_KEYDOWN, open_shop[i], 0));
    RECT client;
    GetClientRect(hwnd, &client);
    int left = client.right/2 - min(250, (client.right - 24)/2);
    int y = max(8, (client.bottom - 314)/2) + 97;
    CHECK(PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(left+100, y+39)));
    CHECK(PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(left+225, y)));
    CHECK(PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(left+225, y+39)));
    CHECK(PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(left+225, y)));
    int leave_shop[] = {VK_ESCAPE, VK_RIGHT, VK_RETURN};
    for (size_t i = 0; i < sizeof leave_shop / sizeof *leave_shop; ++i)
        CHECK(PostMessageW(hwnd, WM_KEYDOWN, leave_shop[i], 0));
    CHECK(choose_game_mode("", slot, sizeof slot) && !strcmp(slot, "campaign.save"));
    int rank = starting_rank + 1;
    CHECK(mode_picker_window() == hwnd && campaign_health_bonus() == rank);
    init_player();
    char long_name[] = "a weapon nickname deliberately longer than the compact sidebar name buffer";
    cur_weapon->o_label = long_name;
    strcpy(prbuf, "active prompt");
    const char *look = screen_inventory_look(cur_weapon->o_packch);
    CHECK(look && strstr(look, long_name) && strstr(look, "(weapon in hand)"));
    CHECK(!strcmp(prbuf, "active prompt"));
    cur_weapon->o_label = NULL;
    CHECK(food_left == HUNGERTIME + 200 * min(rank, 3));
    THING *ration = pack;
    while (ration && ration->o_type != FOOD) ration = next(ration);
    CHECK(ration && ration->o_count == 1 + max(0, rank - 3));
    CHECK(inpack == 5 + max(0, rank - 3));
    fp = fopen("campaign-bank.ini", "r");
    int gold, hp, food, live;
    CHECK(fp && fscanf(fp, "Campaign1 %d %d %d %d", &gold, &hp, &food, &live) == 4);
    CHECK(gold == 0 && hp == rank && food == rank && live == 1);
    fclose(fp);
    CHECK(remove("rogue.save") == 0);
    endwin();
    CHECK(remove("campaign-bank.ini") == 0 && _chdir("..") == 0 && _rmdir(dir) == 0);
    return 0;
}

static int save_confirm_check(void)
{
    initscr();
    selected_mode = MODE_CLASSIC;
    file_name[0] = 0; /* Confirming reports a save error, so the test can inspect it. */
    save_msg = TRUE;
    const char answers[] = {'n', 27, '\r', 'y', 'Y'};
    for (size_t i = 0; i < sizeof answers; ++i) {
        CHECK(PostMessageW(mode_picker_window(), WM_CHAR, answers[i], 0));
        save_game();
        if (answers[i] == 'y' || answers[i] == 'Y')
            CHECK(strstr(huh, "No save slot") != NULL);
        else
            CHECK(!strcmp(huh, "Save and quit? [y/N]") && mpos == 0);
    }
    endwin();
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
    if (!strcmp(argv[1], "lamplight")) return lamplight_check();
    if (!strcmp(argv[1], "save-confirm")) return save_confirm_check();
    if (!strcmp(argv[1], "music-style")) return music_style_check();
    if (!strcmp(argv[1], "room-walls")) return room_wall_check();
    if (!strcmp(argv[1], "item-naming")) return naming_check();
    if (!strcmp(argv[1], "classic-scores")) return scoreboard_check(0);
    if (!strcmp(argv[1], "campaign-scores")) return scoreboard_check(1);
    if (!strcmp(argv[1], "sidebar-scroll")) return sidebar_scroll_check();
    if (!strcmp(argv[1], "direction-arrows")) return direction_arrow_check();
    if (!strcmp(argv[1], "picker")) return picker_check(0);
    if (!strcmp(argv[1], "perk-overflow")) return picker_check(3);
    if (!strcmp(argv[1], "perk-cap")) return picker_check(9);
    if (!strcmp(argv[1], "autosearch")) return autosearch_check();
    if (!strcmp(argv[1], "motion")) return motion_check();
    if (!strcmp(argv[1], "save-destination")) return save_check(0);
    if (!strcmp(argv[1], "restore-name")) return save_check(1);
    return 1;
}
