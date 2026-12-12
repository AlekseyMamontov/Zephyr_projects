# Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
# SPDX-License-Identifier: Apache-2.0

board_runner_args(jlink "--device=STM32F072CB")
board_runner_args(openocd --cmd-pre-init "source [find target/stm32f0x.cfg]")

include(${ZEPHYR_BASE}/boards/common/jlink.board.cmake)
include(${ZEPHYR_BASE}/boards/common/openocd.board.cmake)
