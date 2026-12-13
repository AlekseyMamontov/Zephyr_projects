/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Substitution / filter table applied in the bridge hot path.
 *
 * A table is an array of records. For each forwarded frame the hot path walks
 * the active table and applies the first matching record. Matching compares the
 * ID (under id_mask) and, optionally, data bytes (under data_mask). A match can
 * rewrite the ID, rewrite selected data bytes, or drop the frame.
 *
 * The table is swapped at runtime by pointer: a new table is prepared in the
 * inactive buffer and published with one atomic store, so the hot path always
 * sees a whole old or whole new table (see mb_subst_publish()).
 */

#ifndef MB_SUBST_H_
#define MB_SUBST_H_

#include <stdint.h>
#include <stdbool.h>
#include <zephyr/kernel.h>

/* record.dir */
enum mb_dir {
	MB_DIR_A2B = 0,
	MB_DIR_B2A = 1,
	MB_DIR_BOTH = 2,
};

/* record.action */
enum mb_action {
	MB_ACT_PASS = 0,    /* forward unchanged (an explicit allow) */
	MB_ACT_MODIFY = 1,  /* rewrite id and/or data per the fields below */
	MB_ACT_DROP = 2,    /* do not forward */
};

struct mb_subst_rec {
	uint32_t id;        /* match: frame id ... */
	uint32_t id_mask;   /* ... compared under this mask (0 = match any id) */
	uint8_t  data[8];   /* match: data bytes ... */
	uint8_t  data_mask[8]; /* ... compared under this mask (0 = ignore byte) */
	uint32_t new_id;    /* MODIFY: new id (ignored unless set_id) */
	uint8_t  new_data[8];  /* MODIFY: replacement bytes under set_mask */
	uint8_t  set_mask[8];  /* MODIFY: which data bytes to replace */
	uint8_t  dlc;       /* match: required dlc, or 0xFF = any */
	uint8_t  dir;       /* enum mb_dir */
	uint8_t  action;    /* enum mb_action */
	uint8_t  set_id;    /* MODIFY: 1 = replace id with new_id */
};

#ifndef MB_SUBST_MAX_RECS
#define MB_SUBST_MAX_RECS 32
#endif

struct mb_subst_table {
	uint16_t count;
	struct mb_subst_rec rec[MB_SUBST_MAX_RECS];
};

/* Result of applying the active table to one frame. */
struct mb_subst_result {
	bool drop;
};

/* Apply the active table in-place to a frame travelling in direction `dir`.
 * id/data/dlc are updated when a MODIFY record matches. Hot-path safe. */
struct mb_subst_result mb_subst_apply(enum mb_dir dir, uint32_t *id,
				      uint8_t data[8], uint8_t dlc);

/* Staging / publishing (control-plane side, not the hot path). */
struct mb_subst_table *mb_subst_staging(void);  /* inactive buffer to fill */
void mb_subst_publish(void);                    /* make staging active (atomic) */
void mb_subst_clear_staging(void);              /* empty the staging buffer */

#endif /* MB_SUBST_H_ */
