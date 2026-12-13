# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# The multi_canbridge board lives in multi_canbridge/boards/ (one level up from
# this application), so add that directory as a board root. Then the board is
# found automatically and no -DBOARD_ROOT is needed on the command line.
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(multi_canbridge_stm32)

target_sources(app PRIVATE
	src/main.c
	src/mb_bridge.c
	src/mb_subst.c
	src/mb_internal.c
)

# internal-bus protocol shared with the ESP32 (multi_canbridge_protocol.h)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/include)
