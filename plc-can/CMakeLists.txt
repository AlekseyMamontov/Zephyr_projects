# Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# the plc_can_module board lives in boards/ of this application
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(plc_can)

target_sources(app PRIVATE
	src/main.c
	src/can_node.c
	src/inputs.c
	src/outputs.c
	src/thermocouples.c
	src/node_address.c
	src/status_leds.c
)
