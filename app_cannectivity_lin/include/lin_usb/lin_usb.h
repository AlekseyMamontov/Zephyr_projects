/*
 * Copyright (c) 2026 Oleksii Mamontov <mamontov1@gmail.com>
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief lin_usb USB device class (CANgaroo LindeApiDriver protocol)
 *
 * The class is only the USB transport. Everything that touches the LIN bus
 * (schedule tables, responder table, monitor) lives in a LIN engine that the
 * application registers with lin_usb_register(). Without a registered engine
 * the device still enumerates and answers every request, but does nothing on
 * the bus.
 */

#ifndef LIN_USB_LIN_USB_H_
#define LIN_USB_LIN_USB_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>

#include <lin_usb/lin_usb_protocol.h>
#include <lin_usb/lin_usb_protocol_ext.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief LIN engine callbacks
 *
 * Called from the USB stack thread (control and bulk OUT transfers). They must
 * not block. Any callback may be NULL.
 */
struct lin_usb_ops {
	/** BREQ_BAUDRATE: latch bus config (role, baud, timing). Do not start the bus. */
	int (*configure)(const struct device *dev, uint8_t ch, const lin_usb_bus_config_t *cfg,
			 void *user_data);
	/** BREQ_MODE: start (with table_id/entry_count), stop or pause the channel. */
	int (*set_mode)(const struct device *dev, uint8_t ch, const lin_usb_mode_t *mode,
			void *user_data);
	/** BREQ_SCHEDULE: install entry at slot of entry->table_id. */
	int (*set_schedule_entry)(const struct device *dev, uint8_t ch, uint8_t slot,
				  const lin_usb_schedule_entry_t *entry, void *user_data);
	/** BREQ_FRAME_CONFIG: update an installed entry, matched by LIN ID. */
	int (*update_frame)(const struct device *dev, uint8_t ch,
			    const lin_usb_schedule_entry_t *entry, void *user_data);
	/**
	 * Bulk OUT "set frame": update the payload of a publisher slot.
	 * Return 0 if applied, negative if the LIN ID is not a publisher in the
	 * running schedule (the host then gets an ACK with LIN_USB_FRAME_FLAG_ERROR).
	 */
	int (*set_data)(const struct device *dev, uint8_t ch, const lin_usb_host_frame_t *frame,
			void *user_data);
	/** BREQ_SLEEP_WAKEUP: 0 = go to sleep, 1 = wakeup. */
	int (*sleep_wakeup)(const struct device *dev, uint8_t ch, uint8_t command,
			    void *user_data);
	/** BREQ_BUS_STATE: return LIN_USB_BUS_STATE_*. */
	uint8_t (*get_bus_state)(const struct device *dev, uint8_t ch, void *user_data);
	/** BREQ_IDENTIFY: e.g. blink an LED. */
	void (*identify)(const struct device *dev, uint8_t ch, void *user_data);
	/** USB disabled or reset: stop every channel. */
	void (*reset)(const struct device *dev, void *user_data);
};

/**
 * @brief Register the LIN engine with a lin_usb class instance.
 *
 * @param dev       lin_usb device (DEVICE_DT_GET of the "lin_usb" node).
 * @param ops       Engine callbacks (must stay valid).
 * @param user_data Passed to every callback.
 * @retval 0 on success.
 */
int lin_usb_register(const struct device *dev, const struct lin_usb_ops *ops, void *user_data);

/**
 * @brief Number of LIN channels exposed by a lin_usb class instance.
 */
uint8_t lin_usb_get_channel_count(const struct device *dev);

/**
 * @brief Report a bus event (received/published frame, sleep, wakeup) to the host.
 *
 * Callable from ISR context. echo_id is set to LIN_USB_ECHO_ID_RX and
 * timestamp_ms is filled in if it is zero.
 *
 * @retval 0       queued.
 * @retval -ENOMEM queue full; the frame is counted in BUS_STATE.dropped.
 * @retval -EINVAL invalid channel.
 */
int lin_usb_report_frame(const struct device *dev, const lin_usb_host_frame_t *frame);

#ifdef __cplusplus
}
#endif

#endif /* LIN_USB_LIN_USB_H_ */
