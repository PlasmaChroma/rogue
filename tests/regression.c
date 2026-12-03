#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "windows/render_internal.h"
#include "rogue.h"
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
    checkpoint_turn(TRUE);
    CHECK(GetFileAttributesA("initial.save") == INVALID_FILE_ATTRIBUTES);
    purse = 1234;
    for (int i = 0; i < 99; ++i) checkpoint_turn(FALSE);
    FILE *before = fopen("rogue.save", "rb");
    CHECK(before != NULL);
    size_t len0 = strlen(version) + 1;
    CHECK(encread(header, len0, before) == len0 && encread(header, 80, before) == 80);
    CHECK(rs_restore_file(before) == 0 && purse != 1234);
    fclose(before);
    purse = 1234;
    checkpoint_turn(FALSE);
    FILE *fp = fopen("rogue.save", "rb");
    CHECK(fp != NULL);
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
    if (!strcmp(argv[1], "autosearch")) return autosearch_check();
    if (!strcmp(argv[1], "motion")) return motion_check();
    if (!strcmp(argv[1], "save-destination")) return save_check(0);
    if (!strcmp(argv[1], "restore-name")) return save_check(1);
    return 1;
}
