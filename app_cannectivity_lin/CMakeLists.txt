# Zephyr module app_cannectivity_lin: LIN for CANnectivity.
# The gs_usb class comes from the CANnectivity module.
#
# Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
# SPDX-License-Identifier: Apache-2.0

zephyr_include_directories(include)

add_subdirectory(subsys)
add_subdirectory_ifdef(CONFIG_LIN_STM32 drivers/lin/st)
