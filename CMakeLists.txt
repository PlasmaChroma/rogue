cmake_minimum_required(VERSION 3.16)
project(rogue LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "Use ./configure and make for Unix builds.")
endif()

# The singing bowls (sound/vessel, C++17) come in through sound/vessel_bridge.cpp.
file(GLOB VESSEL_SOURCES ${CMAKE_SOURCE_DIR}/sound/vessel/*.cpp)

add_executable(rogue WIN32
    armor.c chase.c command.c daemon.c daemons.c extern.c fight.c init.c
    io.c list.c mach_dep.c main.c mdport.c misc.c monsters.c move.c
    new_level.c options.c pack.c passages.c potions.c rings.c rip.c rooms.c
    save.c scrolls.c state.c sticks.c things.c vers.c weapons.c wizard.c xcrypt.c
    windows/checkpoint.c windows/game_mode.c windows/mode_picker.c windows/screen.c windows/display.c windows/sidebar.c windows/item_sprite.c windows/animation.c windows/filedialog.c
    sound/sound.c sound/mixer.c sound/dsp.c sound/music.c sound/bender.c sound/modal.c sound/sound_win32.c
    sound/vessel_bridge.cpp ${VESSEL_SOURCES}
)
set_target_properties(rogue PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED YES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
target_include_directories(rogue PRIVATE windows sound)
option(ROGUE_CONNECTED_WALLS "Draw graphical lines and elbows for room walls" OFF)
target_compile_definitions(rogue PRIVATE ROGUE_CONNECTED_WALLS=$<BOOL:${ROGUE_CONNECTED_WALLS}>)
target_compile_definitions(rogue PRIVATE ROGUE_WIN_SCREEN ROGUE_SOUND _CRT_SECURE_NO_WARNINGS
    ALLSCORES SCOREFILE="rogue.scr" LOCKFILE="rogue.lck")
target_link_libraries(rogue PRIVATE user32 gdi32 advapi32 shfolder ws2_32 winmm comdlg32)
if(MSVC)
    target_compile_options(rogue PRIVATE /W4)
    # The original save code names its parameters after the globals they
    # save (count, d_list, places): that's on purpose there.
    set_source_files_properties(state.c PROPERTIES COMPILE_OPTIONS /wd4459)
endif()

# Sounds live in a "sounds" folder beside rogue.exe: the CC0 Kenney set,
# plus generated placeholders for every event Kenney doesn't cover.
add_executable(gen_placeholders sound/tools/gen_placeholders.c sound/modal.c)
target_compile_definitions(gen_placeholders PRIVATE _CRT_SECURE_NO_WARNINGS)
add_custom_command(TARGET rogue POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:rogue>/sounds/placeholder
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:rogue>/sounds/modeled
    COMMAND gen_placeholders $<TARGET_FILE_DIR:rogue>/sounds/placeholder $<TARGET_FILE_DIR:rogue>/sounds/modeled
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/sound/assets/kenney
            $<TARGET_FILE_DIR:rogue>/sounds/kenney
    COMMENT "Copying sounds beside rogue.exe")
add_dependencies(rogue gen_placeholders)

enable_testing()
add_subdirectory(tests)
