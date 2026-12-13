# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# The multi_canbridge board lives in multi_canbridge/boards/ (one level up from
# this application), so add that directory as a board root. Then the board is
# found automatically and no -DBOARD_ROOT is needed on the command line.
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(multi_canbridge_esp32_web)

target_sources(app PRIVATE src/main.c src/wifi.c src/web.c src/can_bus.c src/gvret_server.c
	src/gs_usb_device.c src/usbip_server.c)

# internal-bus protocol shared with the STM32 nodes (multi_canbridge_protocol.h)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/include)

# Linker section for the HTTP resources of "web_service" (see src/web.c)
zephyr_linker_sources(SECTIONS sections-rom.ld)
zephyr_linker_section(NAME http_resource_desc_web_service
		      KVMA RAM_REGION GROUP RODATA_REGION)

# index.html is gzipped at build time and included as a C array
set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated/)
generate_inc_file_for_target(app
	src/web/index.html
	${gen_dir}/index.html.gz.inc
	--gzip)
