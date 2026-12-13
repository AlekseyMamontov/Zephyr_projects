/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Node identity (1..3), taken automatically from the board's compatible so the
 * same firmware runs on MCU1, MCU2 and MCU3 without a build-time switch.
 */

#ifndef MB_NODE_H_
#define MB_NODE_H_

#include <zephyr/devicetree.h>

#if DT_HAS_COMPAT_STATUS_OKAY(canmodule_multi_canbridge_mcu1)
#  define MB_NODE_ID 1
#elif DT_HAS_COMPAT_STATUS_OKAY(canmodule_multi_canbridge_mcu2)
#  define MB_NODE_ID 2
#elif DT_HAS_COMPAT_STATUS_OKAY(canmodule_multi_canbridge_mcu3)
#  define MB_NODE_ID 3
#else
/* Fallback so the app still builds on a plain board; override with -DMB_NODE_ID */
#  ifndef MB_NODE_ID
#    define MB_NODE_ID 1
#  endif
#endif

#endif /* MB_NODE_H_ */
