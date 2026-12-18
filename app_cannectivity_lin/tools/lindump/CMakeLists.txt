# SPDX-License-Identifier: Apache-2.0
# Host build of lindump (not part of the Zephyr firmware build):
#   cmake -B build && cmake --build build

cmake_minimum_required(VERSION 3.16)
project(lindump C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)

add_executable(lindump lindump.c)
target_include_directories(lindump PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include/lin_usb)
target_link_libraries(lindump PRIVATE PkgConfig::LIBUSB)
target_compile_options(lindump PRIVATE -Wall -Wextra)
