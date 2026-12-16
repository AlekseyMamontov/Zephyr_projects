# Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
# SPDX-License-Identifier: Apache-2.0

# Adds lin_usb to the Zephyr USB device library (like gs_usb in CANnectivity)
zephyr_library_amend()

zephyr_library_sources_ifdef(CONFIG_USBD_LIN_USB	class/lin_usb.c)
