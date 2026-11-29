cmake_minimum_required(VERSION 3.20.0)

# плата can_tft_panel лежит в boards/ этого приложения
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(can_tft_panel)
target_sources(app PRIVATE src/main.c src/panel.c)
target_include_directories(app PRIVATE src/ui)
