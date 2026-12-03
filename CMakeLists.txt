cmake_minimum_required(VERSION 3.16)
project(rogue LANGUAGES C)

if(NOT WIN32)
    message(FATAL_ERROR "Use ./configure and make for Unix builds.")
endif()

add_executable(rogue WIN32
    armor.c chase.c command.c daemon.c daemons.c extern.c fight.c init.c
    io.c list.c mach_dep.c main.c mdport.c misc.c monsters.c move.c
    new_level.c options.c pack.c passages.c potions.c rings.c rip.c rooms.c
    save.c scrolls.c state.c sticks.c things.c vers.c weapons.c wizard.c xcrypt.c
    windows/screen.c windows/display.c
)
set_target_properties(rogue PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED YES)
target_include_directories(rogue PRIVATE windows)
target_compile_definitions(rogue PRIVATE ROGUE_WIN_SCREEN _CRT_SECURE_NO_WARNINGS
    ALLSCORES SCOREFILE="rogue.scr" LOCKFILE="rogue.lck")
target_link_libraries(rogue PRIVATE user32 gdi32 advapi32 shfolder ws2_32)
