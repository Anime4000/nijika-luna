/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/odi_gpon_drv.h, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-26: names, only what this driver has. */
/*
 * gpon_drv.h -- between the files of the GPON driver. gpon.c has the one struct
 * nj_gpon_fsm, the lock and the timers. All functions here run with that lock held.
 */
#ifndef NJ_GPON_DRV_H
#define NJ_GPON_DRV_H

#include "gpon_fsm.h"

#define NJ_PON_PORT_MAX_FRAME	0x11010	/* which limit the PON port uses */
#define NJ_MAX_FRAME_1		0x11018	/* limit 1 in bytes. 0: each frame is too long */

/* ---- gpon_hw.c */

const struct nj_gpon_fsm_ops *nj_gpon_hw_ops(void);
void nj_gpon_hw_reset(void);
/* O1, then O2. The line sample corrects it when there is no light. held: O7, and only the OLT ends it */
void nj_gpon_verb_activate(struct nj_gpon_fsm *fsm, bool held);
/* Straight to O1, all rows cleared */
void nj_gpon_verb_deactivate(struct nj_gpon_fsm *fsm);

/* What the last Ranging_Time asked for and what was written. valid is 0 before it. */
struct nj_gpon_ranging_dbg {
	uint32_t valid;
	uint32_t eqd_bits;
	uint32_t min_resp_delay;
	uint32_t multframe;
	uint32_t inframe;
};
void nj_gpon_get_ranging_dbg(struct nj_gpon_ranging_dbg *out);
void nj_gpon_get_ploam_counts(unsigned int *rx, unsigned int *tx);
/* Not sent, because the upstream queue stayed full */
unsigned int nj_gpon_get_ploam_us_dropped(void);
/* The Alloc-IDs of the OLT in the order of the rows, without the one of the OMCI channel */
unsigned int nj_gpon_get_alloc_ids(uint16_t *out, unsigned int max);

void nj_gpon_hw_note_ploam_rx(const struct nj_gpon_ploam *msg);
void nj_gpon_hw_ack_send(uint8_t onu_id, const struct nj_gpon_ploam *acked);
void nj_gpon_hw_gem_port_configure(uint16_t gem_port_id, int activate);
bool nj_gpon_hw_gem_port_encrypted(uint16_t gem_port_id, int encrypted);
int nj_gpon_hw_data_port(unsigned int row, u16 gem, u8 type);
int nj_gpon_hw_tcont(u16 alloc_id);
int nj_gpon_hw_alloc_id_assign(uint16_t alloc_id);
int nj_gpon_hw_alloc_id_release(uint16_t alloc_id);
void nj_gpon_hw_eqd_rewrite(uint32_t eqd_bits);
/* The interval in downstream frames of 125 us, 0 before the first message */
void nj_gpon_hw_note_ber_interval(uint32_t interval_frames);
uint32_t nj_gpon_hw_get_ber_interval_frames(void);
void nj_gpon_hw_send_us_ploam(const struct nj_gpon_ploam *msg);
/* The same with a result, -EBUSY: the queue is full. And the wait until the queue is empty, without the lock */
int nj_gpon_hw_push_us_ploam(const struct nj_gpon_ploam *msg);
int nj_gpon_hw_us_ploam_left(unsigned int wait_us);
/* All multicast of the PON is dropped. Unicast and broadcast pass */
void nj_gpon_hw_drop_multicast(void);
/* Bytes of type 3 preamble before and after ranging (G.984.3 9.2.3.20) */
void nj_gpon_hw_ext_burst_length(uint8_t pre_ranged_preamble_bytes,
				 uint8_t post_o5_preamble_bytes);

/* ---- gpon_isr.c */

/* The words that one service read. A part that was not pending is 0. */
struct nj_gpon_isr_poll_status {
	uint32_t top_sts;
	uint32_t ds_dlt;
	uint32_t us_sts;
};
/* One service of the MAC. Returns the number of messages, 16 at most. */
unsigned int nj_gpon_isr_poll(struct nj_gpon_fsm *fsm, struct nj_gpon_isr_poll_status *status);

/* LOS and LOF, read once and given to the state machine when watch is set. A MAC that is
 * not started answers NJ_GPON_NO_RESPONSE: dark is set, and nothing is given on.
 */
struct nj_gpon_line_sample {
	uint32_t alarms;
	int dark;
	int fed;
	enum nj_gpon_event event;
	const char *cause;
};
void nj_gpon_line_sample(struct nj_gpon_fsm *fsm, int watch, struct nj_gpon_line_sample *out);

/* ---- gpon.c, called by the files above */

/* The line "transmitter off" of the module, for O7 */
void nj_gpon_tx_disable(int disable);
/* Each PLOAM message, dir 0 received and 1 sent */
void nj_gpon_note_ploam(unsigned int dir, const struct nj_gpon_ploam *msg);
/* After each received message, with the state before it */
void nj_gpon_note_message(enum nj_gpon_state prev, const struct nj_gpon_ploam *msg);

#endif /* NJ_GPON_DRV_H */
