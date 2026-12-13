/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mb_subst.h"

/* Two physical buffers; `active` points at whichever is currently live.
 * The hot path only ever dereferences `active`. The control plane fills the
 * other buffer and flips `active` with one store (see mb_subst_publish). */
static struct mb_subst_table table_buffer[2];
static struct mb_subst_table *volatile active_table = &table_buffer[0];

static inline struct mb_subst_table *standby_table(void)
{
	return (active_table == &table_buffer[0]) ? &table_buffer[1]
						  : &table_buffer[0];
}

struct mb_subst_result mb_subst_apply(enum mb_dir dir, uint32_t *id,
				      uint8_t data[8], uint8_t dlc)
{
	struct mb_subst_result res = { .drop = false };
	const struct mb_subst_table *table = active_table; /* one load of the live table */

	for (uint16_t i = 0; i < table->count; i++) {
		const struct mb_subst_rec *r = &table->rec[i];

		/* direction */
		if (r->dir != MB_DIR_BOTH && r->dir != (uint8_t)dir) {
			continue;
		}
		/* id */
		if (((*id ^ r->id) & r->id_mask) != 0u) {
			continue;
		}
		/* dlc */
		if (r->dlc != 0xFFu && r->dlc != dlc) {
			continue;
		}
		/* data */
		bool data_ok = true;
		for (int b = 0; b < 8; b++) {
			if (((data[b] ^ r->data[b]) & r->data_mask[b]) != 0u) {
				data_ok = false;
				break;
			}
		}
		if (!data_ok) {
			continue;
		}

		/* first match wins */
		switch (r->action) {
		case MB_ACT_DROP:
			res.drop = true;
			return res;
		case MB_ACT_MODIFY:
			if (r->set_id) {
				*id = r->new_id;
			}
			for (int b = 0; b < 8; b++) {
				data[b] = (data[b] & (uint8_t)~r->set_mask[b]) |
					  (r->new_data[b] & r->set_mask[b]);
			}
			return res;
		case MB_ACT_PASS:
		default:
			return res;
		}
	}
	return res; /* no match: forward unchanged */
}

struct mb_subst_table *mb_subst_staging(void)
{
	return standby_table();
}

void mb_subst_clear_staging(void)
{
	standby_table()->count = 0;
}

void mb_subst_publish(void)
{
	/* Publish the staged table. The store of active_table is atomic on
	 * Cortex-M (aligned 32-bit pointer); the hot path then reads the whole
	 * new table. */
	active_table = standby_table();
}
