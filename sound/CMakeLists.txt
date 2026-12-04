# Standalone build for the sound prototype.  Deliberately separate from
# the game's top-level CMakeLists.txt until it is integrated.
#
#   cmake -S sound -B sound/build -G "Visual Studio 17 2022" -A x64
#   cmake --build sound/build --config Release
cmake_minimum_required(VERSION 3.16)
project(rogue_sound LANGUAGES C CXX)

# The singing bowls (vessel/, C++17) come in through vessel_bridge.cpp.
file(GLOB VESSEL_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/vessel/*.cpp)
add_library(rogue_sound STATIC sound.c mixer.c dsp.c music.c bender.c modal.c sound_win32.c sound_null.c
            vessel_bridge.cpp ${VESSEL_SOURCES})
set_target_properties(rogue_sound PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
target_include_directories(rogue_sound PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(MSVC)
    target_compile_definitions(rogue_sound PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(rogue_sound PRIVATE /W4)
endif()
if(WIN32)
    target_link_libraries(rogue_sound PUBLIC winmm)
endif()

add_executable(snd_demo tools/snd_demo.c)
target_link_libraries(snd_demo PRIVATE rogue_sound)

add_executable(gen_placeholders tools/gen_placeholders.c modal.c)
if(MSVC)
    target_compile_definitions(gen_placeholders PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_link_libraries(gen_placeholders PRIVATE m)
endif()
