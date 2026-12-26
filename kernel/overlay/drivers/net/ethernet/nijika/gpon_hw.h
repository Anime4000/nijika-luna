/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/odi_gpon_hw.h, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-26: names, kernel headers only, the parts that this driver does not use are out. */
/*
 * gpon_hw.h -- register offsets and fields of the GPON MAC block: framers, PLOAM
 * queues, key engine. Offsets are in the switch core. The facts are in
 * docs/hw/gpon.md too. No register access here.
 *
 * NJ_GPON_<register>_OFF (or _BASE plus <register>(n) for an array),
 * NJ_GPON_<register>_<field>_GET/_SET for a field, NJ_GPON_<register>_<field> for a
 * mask of one bit. The tables for GEM ports and Alloc-IDs are in gpon_cam.h.
 */
#ifndef NJ_GPON_HW_H
#define NJ_GPON_HW_H

#include <linux/types.h>

/* ---- PON MAC global/control, 0x700000-0x7002ff */

/* PONMAC_RESET: 0x70000c */
#define NJ_GPON_PONMAC_RESET_OFF	0x70000cU
#define NJ_GPON_PONMAC_RESET_RESET_COMPLETE	(1U << 8)	/* set once a RESET_REQ pulse has finished */
static inline uint32_t NJ_GPON_PONMAC_RESET_RESET_COMPLETE_GET(uint32_t reg)
{
	return (reg >> 8) & 0x1U;
}
static inline uint32_t NJ_GPON_PONMAC_RESET_RESET_REQ_GET(uint32_t reg)
{
	return (reg >> 0) & 0x1U;
}
static inline uint32_t NJ_GPON_PONMAC_RESET_RESET_REQ_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 0)) | ((val & 0x1U) << 0);
}

/* PONMAC_DECRYPT_BYPASS: 0x700020 */
#define NJ_GPON_PONMAC_DECRYPT_BYPASS_OFF	0x700020U
static inline uint32_t NJ_GPON_PONMAC_DECRYPT_BYPASS_BYPASS_GET(uint32_t reg)
{
	return (reg >> 0) & 0x1U;
}
static inline uint32_t NJ_GPON_PONMAC_DECRYPT_BYPASS_BYPASS_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 0)) | ((val & 0x1U) << 0);
}

/* PONMAC_IRQ_ENABLE: 0x700040 -- top-level aggregate, one bit per sub-block */
#define NJ_GPON_PONMAC_IRQ_ENABLE_OFF	0x700040U
#define NJ_GPON_PONMAC_IRQ_ENABLE_US_GEM	(1U << 6)
#define NJ_GPON_PONMAC_IRQ_ENABLE_US_FRAMER	(1U << 5)
#define NJ_GPON_PONMAC_IRQ_ENABLE_DS_GEM	(1U << 4)
#define NJ_GPON_PONMAC_IRQ_ENABLE_DS_DECRYPT	(1U << 3)
#define NJ_GPON_PONMAC_IRQ_ENABLE_DS_CAPTURE	(1U << 2)
#define NJ_GPON_PONMAC_IRQ_ENABLE_DS_FRAMER	(1U << 1)

/* PONMAC_IRQ_PENDING: 0x700044, same bit layout as PONMAC_IRQ_ENABLE
 * minus bit 0, which has no pending counterpart
 */
#define NJ_GPON_PONMAC_IRQ_PENDING_OFF	0x700044U
#define NJ_GPON_PONMAC_IRQ_PENDING_US_FRAMER	(1U << 5)
#define NJ_GPON_PONMAC_IRQ_PENDING_DS_FRAMER	(1U << 1)

/* ---- Downstream framer, 0x701000-0x7013ff */

/* DSF_IRQ_EVENT: 0x701000 */
#define NJ_GPON_DSF_IRQ_EVENT_OFF	0x701000U
#define NJ_GPON_DSF_IRQ_EVENT_LOS_CHG	(1U << 0)
#define NJ_GPON_DSF_IRQ_EVENT_LOF_CHG	(1U << 1)
#define NJ_GPON_DSF_IRQ_EVENT_FEC_CHG	(1U << 2)
#define NJ_GPON_DSF_IRQ_EVENT_LOM_CHG	(1U << 3)
#define NJ_GPON_DSF_IRQ_EVENT_SN_REQUEST	(1U << 8)
#define NJ_GPON_DSF_IRQ_EVENT_RANGING_REQUEST	(1U << 9)
#define NJ_GPON_DSF_IRQ_EVENT_PLOAM_RX	(1U << 10)
#define NJ_GPON_DSF_IRQ_EVENT_PPS_CHG	(1U << 11)
#define NJ_GPON_DSF_IRQ_EVENT_ANY_EVENT	(1U << 15)

/* DSF_IRQ_ENABLE: 0x701004, same bit positions as DSF_IRQ_EVENT */
#define NJ_GPON_DSF_IRQ_ENABLE_OFF	0x701004U

/* What the bus answers for a register of the GPON MAC that nothing
 * decodes: the block not clocked or not out of reset. It is not register
 * content, and as an alarm word it would read LOS|LOF|FEC|LOM. The top
 * region (0x700000-0x700280) answers at any time; from 0x701000 up this
 * is the reply until the MAC is brought up (another open implementation's
 * measurements).
 */
#define NJ_GPON_NO_RESPONSE	0xca0eca0fU

/* DSF_ALARM_STATE: 0x701008 -- the four live alarm bits */
#define NJ_GPON_DSF_ALARM_STATE_OFF	0x701008U
#define NJ_GPON_DSF_ALARM_STATE_LOS_NOW	(1U << 0)
#define NJ_GPON_DSF_ALARM_STATE_LOF_NOW	(1U << 1)
#define NJ_GPON_DSF_ALARM_STATE_FEC_NOW	(1U << 2)
#define NJ_GPON_DSF_ALARM_STATE_LOM_NOW	(1U << 3)

/* DSF_ONU_STATE: 0x701010 -- also the O1-O7 state mirror software
 * maintains
 */
#define NJ_GPON_DSF_ONU_STATE_OFF	0x701010U
static inline uint32_t NJ_GPON_DSF_ONU_STATE_ASSIGNED_ONU_ID_GET(uint32_t reg)
{
	return (reg >> 8) & 0xffU;
}
static inline uint32_t NJ_GPON_DSF_ONU_STATE_ASSIGNED_ONU_ID_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0xffU << 8)) | ((val & 0xffU) << 8);
}
static inline uint32_t NJ_GPON_DSF_ONU_STATE_ACTIVATION_STATE_GET(uint32_t reg)
{
	return (reg >> 0) & 0xfU;
}
static inline uint32_t NJ_GPON_DSF_ONU_STATE_ACTIVATION_STATE_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0xfU << 0)) | ((val & 0xfU) << 0);
}

/* DSF_SETUP: 0x701014 -- read and re-asserted unchanged during
 * Upstream_Overhead processing in every capture this driver has seen
 * (R/W both 0x00000620); field layout not needed by this
 * driver since it only ever replays the value it read back, the same
 * posture as the USF_MIN_RESP_DELAY re-assert (gpon_hw.c
 * hw_set_upstream_overhead()).
 */
#define NJ_GPON_DSF_SETUP_OFF	0x701014U

/* DSF_LOS_SETUP: 0x701040 -- which loss-of-signal sources count, their
 * polarity, and their live state
 */
#define NJ_GPON_DSF_LOS_SETUP_OFF	0x701040U
static inline uint32_t NJ_GPON_DSF_LOS_SETUP_OPTICS_LOS_ON_GET(uint32_t reg)
{
	return (reg >> 0) & 0x1U;
}
static inline uint32_t NJ_GPON_DSF_LOS_SETUP_OPTICS_LOS_ON_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 0)) | ((val & 0x1U) << 0);
}
static inline uint32_t NJ_GPON_DSF_LOS_SETUP_OPTICS_LOS_INVERT_GET(uint32_t reg)
{
	return (reg >> 1) & 0x1U;
}
static inline uint32_t NJ_GPON_DSF_LOS_SETUP_CLOCK_LOS_ON_GET(uint32_t reg)
{
	return (reg >> 2) & 0x1U;
}
static inline uint32_t NJ_GPON_DSF_LOS_SETUP_CLOCK_LOS_INVERT_GET(uint32_t reg)
{
	return (reg >> 3) & 0x1U;
}
static inline uint32_t NJ_GPON_DSF_LOS_SETUP_LOS_DEBOUNCE_GET(uint32_t reg)
{
	return (reg >> 4) & 0x1U;
}
static inline uint32_t NJ_GPON_DSF_LOS_SETUP_OPTICS_LOS_NOW_GET(uint32_t reg)
{
	return (reg >> 8) & 0x1U;
}
static inline uint32_t NJ_GPON_DSF_LOS_SETUP_CLOCK_LOS_NOW_GET(uint32_t reg)
{
	return (reg >> 10) & 0x1U;
}

/* DSF_SUPERFRAME: 0x701048 -- the downstream superframe counter, as the
 * framer keeps it (G.984.3 clause 8.1.3.2: the low 30 bits of the Ident
 * field, one count per 125 us frame)
 */
#define NJ_GPON_DSF_SUPERFRAME_OFF	0x701048U
static inline uint32_t NJ_GPON_DSF_SUPERFRAME_COUNT_GET(uint32_t reg)
{
	return (reg >> 0) & 0x3fffffffU;
}

/* The downstream link counters, 0x701180-0x7011c8: each clears when it is
 * read and stays at all ones once full, so the one reader is the counter
 * sampler (nj_gpon_ctr.c, which has the field layout of the shared
 * registers). The REI upstream PLOAM (G.984.3 clause 9.2.4.8) carries the
 * DSF_BIP_ERR_BLOCKS count, the register the react capture reads before
 * every REI send; the sampler keeps it for the BER timer.
 */
#define NJ_GPON_DSF_BIP_ERR_BLOCKS_OFF	0x701180U
#define NJ_GPON_DSF_BIP_ERR_BITS_OFF	0x701184U
#define NJ_GPON_DSF_FEC_CORR_BITS_OFF	0x701188U
#define NJ_GPON_DSF_FEC_CORR_BYTES_OFF	0x70118cU
#define NJ_GPON_DSF_FEC_CORR_CW_OFF	0x701190U
#define NJ_GPON_DSF_FEC_UNCORR_CW_OFF	0x701194U
#define NJ_GPON_DSF_SYNC_ERRS_OFF	0x701198U
#define NJ_GPON_DSF_PLOAM_OK_OFF	0x70119cU
#define NJ_GPON_DSF_PLOAM_ERRS_OFF	0x7011a0U
#define NJ_GPON_DSF_BWMAP_ERRS_OFF	0x7011a4U
#define NJ_GPON_DSF_BWMAP_INVALID_OFF	0x7011a8U
#define NJ_GPON_DSF_ACTIVATION_REQS_OFF	0x7011acU
#define NJ_GPON_DSF_BWMAP_OK_OFF	0x7011b0U
#define NJ_GPON_DSF_GEM_LOS_OFF	0x7011b4U
#define NJ_GPON_DSF_GEM_HEC_CORR_OFF	0x7011b8U
#define NJ_GPON_DSF_GEM_IDLE_OFF	0x7011bcU
#define NJ_GPON_DSF_GEM_ERRS_OFF	0x7011c0U
#define NJ_GPON_DSF_GEM_NON_IDLE_OFF	0x7011c4U
#define NJ_GPON_DSF_PLEND_CORR_OFF	0x7011c8U

/* DSF_PLOAM_RX_CTL: 0x701080 -- downstream PLOAM FIFO handshake */
#define NJ_GPON_DSF_PLOAM_RX_CTL_OFF	0x701080U
static inline uint32_t NJ_GPON_DSF_PLOAM_RX_CTL_POP_GET(uint32_t reg)
{
	return (reg >> 0) & 0x1U;
}
static inline uint32_t NJ_GPON_DSF_PLOAM_RX_CTL_POP_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 0)) | ((val & 0x1U) << 0);
}
static inline uint32_t NJ_GPON_DSF_PLOAM_RX_CTL_FIFO_FULL_GET(uint32_t reg)
{
	return (reg >> 4) & 0x1U;
}
static inline uint32_t NJ_GPON_DSF_PLOAM_RX_CTL_FIFO_EMPTY_GET(uint32_t reg)
{
	return (reg >> 5) & 0x1U;
}

/* DSF_PLOAM_RX_WORD: 0x7010a0, array 0..7 -- only entries 0..5 are read
 * by the stock driver; entries 6-7 exist in the table but carry no
 * message content.
 */
#define NJ_GPON_DSF_PLOAM_RX_WORD_BASE	0x7010a0U
#define NJ_GPON_DSF_PLOAM_RX_WORD(n)	(NJ_GPON_DSF_PLOAM_RX_WORD_BASE + 4U * (uint32_t)(n))
#define NJ_GPON_DS_PLOAM_WORDS	6U	/* words actually carrying message content, of the 8 the array declares */
static inline uint32_t NJ_GPON_DSF_PLOAM_RX_WORD_MSG_WORD_GET(uint32_t reg)
{
	return (reg >> 0) & 0xffffU;
}

/* ---- Downstream GEM, 0x704000-0x7040ff */

/* DS_GEM_MISC_SEL: 0x704064 and DS_GEM_MISC_COUNT: 0x704068 -- one
 * counter at a time: write its index to the selector, read the count.
 * Clear on read (nj_gpon_ctr.c has the indices).
 */
#define NJ_GPON_DS_GEM_MISC_SEL_OFF	0x704064U
#define NJ_GPON_DS_GEM_MISC_COUNT_OFF	0x704068U

/* ---- Upstream framer, 0x705000-0x7052ff */

/* USF_IRQ_EVENT: 0x705000 */
#define NJ_GPON_USF_IRQ_EVENT_OFF	0x705000U
#define NJ_GPON_USF_IRQ_EVENT_DYING_GASP_SENT	(1U << 0)
#define NJ_GPON_USF_IRQ_EVENT_FEC_CHG	(1U << 2)
#define NJ_GPON_USF_IRQ_EVENT_URGENT_Q_EMPTY	(1U << 5)
#define NJ_GPON_USF_IRQ_EVENT_NORMAL_Q_EMPTY	(1U << 7)
#define NJ_GPON_USF_IRQ_EVENT_SD_TOO_LONG	(1U << 8)
#define NJ_GPON_USF_IRQ_EVENT_SD_MISMATCH	(1U << 9)
#define NJ_GPON_USF_IRQ_EVENT_ALL_Q_EMPTY	(1U << 10)
#define NJ_GPON_USF_IRQ_EVENT_ANY_EVENT	(1U << 15)

/* USF_IRQ_ENABLE: 0x705004, same bit positions as USF_IRQ_EVENT */
#define NJ_GPON_USF_IRQ_ENABLE_OFF	0x705004U

/* USF_STATE: 0x705008 -- the three live status bits */
#define NJ_GPON_USF_STATE_OFF	0x705008U
#define NJ_GPON_USF_STATE_NORMAL_Q_EMPTY	(1U << 7)
#define NJ_GPON_USF_STATE_URGENT_Q_EMPTY	(1U << 5)
#define NJ_GPON_USF_STATE_FEC_ON	(1U << 2)

/* USF_ONU_ID: 0x705010 */
#define NJ_GPON_USF_ONU_ID_OFF	0x705010U
static inline uint32_t NJ_GPON_USF_ONU_ID_TX_ONU_ID_GET(uint32_t reg)
{
	return (reg >> 8) & 0xffU;
}
static inline uint32_t NJ_GPON_USF_ONU_ID_TX_ONU_ID_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0xffU << 8)) | ((val & 0xffU) << 8);
}

/* USF_EQ_DELAY: 0x705044 -- equalization delay, applied once ranging
 * completes: FRAMES whole frames plus EQD bits within the frame
 */
#define NJ_GPON_USF_EQ_DELAY_OFF	0x705044U
static inline uint32_t NJ_GPON_USF_EQ_DELAY_FRAMES_GET(uint32_t reg)
{
	return (reg >> 24) & 0x7U;
}
static inline uint32_t NJ_GPON_USF_EQ_DELAY_FRAMES_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x7U << 24)) | ((val & 0x7U) << 24);
}
static inline uint32_t NJ_GPON_USF_EQ_DELAY_EQD_GET(uint32_t reg)
{
	return (reg >> 0) & 0x3ffffU;
}
static inline uint32_t NJ_GPON_USF_EQ_DELAY_EQD_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x3ffffU << 0)) | ((val & 0x3ffffU) << 0);
}

/* USF_MIN_RESP_DELAY: 0x705040 -- minimum-response-delay guard values.
 * DELAY_HI (bits 15:7, 9 bits) is the field this driver's own EqD formula
 * reads before every USF_EQ_DELAY write (gpon_hw.c); DELAY_LO (bits
 * 6:0, 7 bits) is read back unchanged by this driver, not otherwise used.
 */
#define NJ_GPON_USF_MIN_RESP_DELAY_OFF	0x705040U
static inline uint32_t NJ_GPON_USF_MIN_RESP_DELAY_DELAY_HI_GET(uint32_t reg)
{
	return (reg >> 7) & 0x1ffU;
}
static inline uint32_t NJ_GPON_USF_MIN_RESP_DELAY_DELAY_LO_GET(uint32_t reg)
{
	return (reg >> 0) & 0x7fU;
}

/* USF_LASER_MARGIN: 0x70504c -- laser on/off timing margins */
#define NJ_GPON_USF_LASER_MARGIN_OFF	0x70504cU
static inline uint32_t NJ_GPON_USF_LASER_MARGIN_ON_MARGIN_GET(uint32_t reg)
{
	return (reg >> 8) & 0x3fU;
}
static inline uint32_t NJ_GPON_USF_LASER_MARGIN_ON_MARGIN_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x3fU << 8)) | ((val & 0x3fU) << 8);
}
static inline uint32_t NJ_GPON_USF_LASER_MARGIN_OFF_MARGIN_GET(uint32_t reg)
{
	return (reg >> 0) & 0x3fU;
}
static inline uint32_t NJ_GPON_USF_LASER_MARGIN_OFF_MARGIN_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x3fU << 0)) | ((val & 0x3fU) << 0);
}

/* USF_BURST_HDR_SETUP: 0x705054 -- burst overhead (G.984.3 BOH) length
 * and repeat count
 */
#define NJ_GPON_USF_BURST_HDR_SETUP_OFF	0x705054U
static inline uint32_t NJ_GPON_USF_BURST_HDR_SETUP_REPEAT_GET(uint32_t reg)
{
	return (reg >> 8) & 0xfU;
}
static inline uint32_t NJ_GPON_USF_BURST_HDR_SETUP_REPEAT_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0xfU << 8)) | ((val & 0xfU) << 8);
}
static inline uint32_t NJ_GPON_USF_BURST_HDR_SETUP_LENGTH_GET(uint32_t reg)
{
	return (reg >> 0) & 0xffU;
}
static inline uint32_t NJ_GPON_USF_BURST_HDR_SETUP_LENGTH_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0xffU << 0)) | ((val & 0xffU) << 0);
}

/* USF_BURST_HDR_BYTE: 0x705080, array 0..11 -- the burst-overhead
 * pattern bytes, one per array entry
 */
#define NJ_GPON_USF_BURST_HDR_BYTE_BASE	0x705080U
#define NJ_GPON_USF_BURST_HDR_BYTE(n)	(NJ_GPON_USF_BURST_HDR_BYTE_BASE + 4U * (uint32_t)(n))
static inline uint32_t NJ_GPON_USF_BURST_HDR_BYTE_VALUE_GET(uint32_t reg)
{
	return (reg >> 0) & 0xffU;
}
static inline uint32_t NJ_GPON_USF_BURST_HDR_BYTE_VALUE_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0xffU << 0)) | ((val & 0xffU) << 0);
}

/* USF_PLOAM_TX_CTL: 0x7050c0 -- upstream PLOAM enqueue handshake, two
 * priority queues
 */
#define NJ_GPON_USF_PLOAM_TX_CTL_OFF	0x7050c0U
#define NJ_GPON_USF_PLOAM_TX_CTL_URGENT_FULL	(1U << 4)
#define NJ_GPON_USF_PLOAM_TX_CTL_URGENT_EMPTY	(1U << 5)
static inline uint32_t NJ_GPON_USF_PLOAM_TX_CTL_PUSH_GET(uint32_t reg)
{
	return (reg >> 0) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_CTL_PUSH_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 0)) | ((val & 0x1U) << 0);
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_CTL_URGENT_FULL_GET(uint32_t reg)
{
	return (reg >> 4) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_CTL_URGENT_EMPTY_GET(uint32_t reg)
{
	return (reg >> 5) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_CTL_NORMAL_FULL_GET(uint32_t reg)
{
	return (reg >> 6) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_CTL_NORMAL_EMPTY_GET(uint32_t reg)
{
	return (reg >> 7) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_CTL_MSG_TYPE_GET(uint32_t reg)
{
	return (reg >> 8) & 0x7U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_CTL_MSG_TYPE_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x7U << 8)) | ((val & 0x7U) << 8);
}
/* MSG_TYPE values (observed on the wire, not a G.984.3 fact): NOT a
 * simple urgent/normal binary split (an earlier draft guess, flagged
 * wrong by direct capture evidence: two real activation captures show
 * values 0x01 (every software-driven reply this driver sends at run time
 * -- Acknowledge, Encryption_Key, and by extension Password, all observed
 * at USF_PLOAM_TX_CTL 0x100/0x101), 0x05, 0x06, 0x07 (the three messages
 * gpondev/gponsn pre-arm once into their own fixed FIFO slots for
 * AUTONOMOUS hardware transmission -- Dying_Gasp, Serial_Number_ONU,
 * No_Message respectively -- never re-sent by software after that one
 * init write, gpon_init.c). NJ_GPON_PLOAM_TYPE_REPLY is the one
 * value this driver's own run-time send path (gpon_hw.c send_us_ploam)
 * ever uses; the three pre-armed slot values are baked into the generated
 * init table's own literal writes, not named here.
 */
#define NJ_GPON_PLOAM_TYPE_REPLY	1U

/* USF_PLOAM_TX_WORD: 0x7050e0, array 0..7 -- only entries 0..5 are
 * written by the stock driver, mirroring the downstream read
 */
#define NJ_GPON_USF_PLOAM_TX_WORD_BASE	0x7050e0U
#define NJ_GPON_USF_PLOAM_TX_WORD(n)	(NJ_GPON_USF_PLOAM_TX_WORD_BASE + 4U * (uint32_t)(n))
#define NJ_GPON_US_PLOAM_WORDS	6U
static inline uint32_t NJ_GPON_USF_PLOAM_TX_WORD_MSG_WORD_GET(uint32_t reg)
{
	return (reg >> 0) & 0xffffU;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_WORD_MSG_WORD_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0xffffU << 0)) | ((val & 0xffffU) << 0);
}

/* USF_PLOAM_TX_SETUP: 0x705100 */
#define NJ_GPON_USF_PLOAM_TX_SETUP_OFF	0x705100U
static inline uint32_t NJ_GPON_USF_PLOAM_TX_SETUP_ONU_ID_OVERRIDE_GET(uint32_t reg)
{
	return (reg >> 0) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_SETUP_CRC_INSERT_GET(uint32_t reg)
{
	return (reg >> 1) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_SETUP_FLUSH_GET(uint32_t reg)
{
	return (reg >> 4) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_PLOAM_TX_SETUP_FLUSH_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 4)) | ((val & 0x1U) << 4);
}

/* USF_DYING_GASP: 0x705184 -- dying-gasp status */
#define NJ_GPON_USF_DYING_GASP_OFF	0x705184U
static inline uint32_t NJ_GPON_USF_DYING_GASP_ACTIVE_GET(uint32_t reg)
{
	return (reg >> 8) & 0x1U;
}
static inline uint32_t NJ_GPON_USF_DYING_GASP_SENT_COUNT_GET(uint32_t reg)
{
	return (reg >> 4) & 0xfU;
}
static inline uint32_t NJ_GPON_USF_DYING_GASP_SEND_LIMIT_GET(uint32_t reg)
{
	return (reg >> 0) & 0xfU;
}

/* USF_MISC_SEL: 0x705140 and USF_MISC_COUNT: 0x705148 -- the upstream
 * counters, selected the same way as DS_GEM_MISC_SEL. Clear on read.
 */
#define NJ_GPON_USF_MISC_SEL_OFF	0x705140U
#define NJ_GPON_USF_MISC_COUNT_OFF	0x705148U

/* ---- Downstream key engine, 0x703000-0x70329f */

/* DSK_SWITCH_ARM: 0x703010 -- arms the hitless key switchover at the
 * superframe count in DSK_SWITCH_FRAME
 */
#define NJ_GPON_DSK_SWITCH_ARM_OFF	0x703010U
static inline uint32_t NJ_GPON_DSK_SWITCH_ARM_ARM_GET(uint32_t reg)
{
	return (reg >> 15) & 0x1U;
}
static inline uint32_t NJ_GPON_DSK_SWITCH_ARM_ARM_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 15)) | ((val & 0x1U) << 15);
}
static inline uint32_t NJ_GPON_DSK_SWITCH_ARM_ACTIVE_SLOT_GET(uint32_t reg)
{
	return (reg >> 14) & 0x1U;
}

/* DSK_SWITCH_FRAME: 0x703014 -- the downstream superframe count to switch
 * keys at, sourced from the OLT's own Key_switching_time PLOAM message
 */
#define NJ_GPON_DSK_SWITCH_FRAME_OFF	0x703014U
static inline uint32_t NJ_GPON_DSK_SWITCH_FRAME_SUPERFRAME_GET(uint32_t reg)
{
	return (reg >> 0) & 0x3fffffffU;
}
static inline uint32_t NJ_GPON_DSK_SWITCH_FRAME_SUPERFRAME_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x3fffffffU << 0)) | ((val & 0x3fffffffU) << 0);
}

/* DSK_KEY_LOAD: 0x703020 -- one 16-bit word of a 128-bit (8-word) key per
 * write, targeting one of the two hitless-switch key slots
 */
#define NJ_GPON_DSK_KEY_LOAD_OFF	0x703020U
#define NJ_GPON_DSK_KEY_LOAD_WRITE_DONE	(1U << 14)	/* set once the word written is taken */
static inline uint32_t NJ_GPON_DSK_KEY_LOAD_WRITE_REQ_GET(uint32_t reg)
{
	return (reg >> 15) & 0x1U;
}
static inline uint32_t NJ_GPON_DSK_KEY_LOAD_WRITE_REQ_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 15)) | ((val & 0x1U) << 15);
}
static inline uint32_t NJ_GPON_DSK_KEY_LOAD_WRITE_DONE_GET(uint32_t reg)
{
	return (reg >> 14) & 0x1U;
}
static inline uint32_t NJ_GPON_DSK_KEY_LOAD_SLOT_GET(uint32_t reg)
{
	return (reg >> 7) & 0x1U;
}
static inline uint32_t NJ_GPON_DSK_KEY_LOAD_SLOT_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x1U << 7)) | ((val & 0x1U) << 7);
}
static inline uint32_t NJ_GPON_DSK_KEY_LOAD_WORD_INDEX_GET(uint32_t reg)
{
	return (reg >> 0) & 0x7U;
}
static inline uint32_t NJ_GPON_DSK_KEY_LOAD_WORD_INDEX_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0x7U << 0)) | ((val & 0x7U) << 0);
}
#define NJ_GPON_DSK_KEY_WORDS	8U	/* 8 x 16-bit words = 128-bit AES key */
#define NJ_GPON_DSK_SLOT_CURRENT	0U
#define NJ_GPON_DSK_SLOT_NEXT	1U

/* DSK_KEY_WORD: 0x703024 */
#define NJ_GPON_DSK_KEY_WORD_OFF	0x703024U
static inline uint32_t NJ_GPON_DSK_KEY_WORD_KEY_BITS_GET(uint32_t reg)
{
	return (reg >> 0) & 0xffffU;
}
static inline uint32_t NJ_GPON_DSK_KEY_WORD_KEY_BITS_SET(uint32_t reg, uint32_t val)
{
	return (reg & ~(0xffffU << 0)) | ((val & 0xffffU) << 0);
}

#endif /* NJ_GPON_HW_H */
