# Build these checks against the same sources, definitions and libraries as the game.
get_target_property(game_sources rogue SOURCES)
add_executable(rogue_regression EXCLUDE_FROM_ALL regression.c)
foreach(source IN LISTS game_sources)
    get_filename_component(path "${source}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
    target_sources(rogue_regression PRIVATE "${path}")
endforeach()
target_include_directories(rogue_regression PRIVATE "${PROJECT_SOURCE_DIR}"
    $<TARGET_PROPERTY:rogue,INCLUDE_DIRECTORIES>)
target_compile_definitions(rogue_regression PRIVATE main=rogue_game_main
    $<TARGET_PROPERTY:rogue,COMPILE_DEFINITIONS>)
target_link_libraries(rogue_regression PRIVATE $<TARGET_PROPERTY:rogue,LINK_LIBRARIES>)
set_target_properties(rogue_regression PROPERTIES C_STANDARD 17 CXX_STANDARD 17)
foreach(check lamplight save-confirm music-style room-walls item-naming perk-overflow perk-cap classic-scores campaign-scores save-destination restore-name motion autosearch picker direction-arrows sidebar-scroll)
    add_test(NAME ${check} COMMAND rogue_regression ${check})
endforeach()
