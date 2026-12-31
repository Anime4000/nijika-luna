// SPDX-FileCopyrightText: 2026 Andre Ziviani
// SPDX-License-Identifier: GPL-2.0-or-later
// Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/odi_gpon_hw.c,
// commit 6aa8212479e2f3312003a5075f4791d95570694a.
// Changed for Nijika Luna, 2026-12-26: names, own access to the registers and tables
// (switch.h, gpon_cam.h), shorter comments, the lock is that of gpon.c. Out: the kept O7, the
// data GEM ports, the debug reads of the tables and the parts for a build on the PC. New:
// an activation forgets the old time for a key switch.
/*
 * gpon_hw.c -- what the state machine (gpon_fsm.c) and the PLOAM dispatch (gpon_isr.c) do
 * in the registers of the GPON MAC. Facts: docs/hw/gpon.md. "The capture" is a recorded
 * activation of the stock firmware, test/fixtures/gpon-activation.txt.
 *
 * All functions run with the lock of gpon.c held.
 */
#include <linux/errno.h>
#include <linux/printk.h>
#include <linux/random.h>
#include <linux/ratelimit.h>
#include <linux/string.h>

#include "gpon_cam.h"
#include "gpon_drv.h"
#include "gpon_hw.h"
#include "switch.h"

#define NJ_GPON_HW_WARN(fmt, ...) pr_warn_ratelimited("nijika-gpon: " fmt, ##__VA_ARGS__)

/* ---- Small hardware-shadow state this leaf layer keeps, documented at
 * each field -- none of it is FSM state (struct nj_gpon_fsm has that);
 * this is CAM-row bookkeeping and a couple of values one register write
 * needs that a later one supplies (gpon_fsm.h's own ops contract has
 * no channel for that, so the two calls share it here instead).
 */
struct nj_gpon_hw_state {
	/* Cached from the last set_upstream_overhead() call, reused by
	 * set_eqd()'s own "ranged" burst-overhead reconfigure: the USF_BURST_HDR_BYTE
	 * bytes written at Ranging_Time are the OLT's own type3_pattern/
	 * delimiter repeated, not new values.
	 */
	uint8_t boh_pattern;
	uint8_t boh_delimiter[3];
	int boh_valid;
	/* Bytes of each burst that are not type 3 preamble: guard plus type 1
	 * and type 2 preamble (Upstream_Overhead bit counts, rounded to bytes)
	 * plus the 3 delimiter bytes. USF_BURST_HDR_SETUP.LENGTH = this + type 3 bytes.
	 */
	uint8_t boh_fixed_bytes;
	/* USF_BURST_HDR_SETUP.LENGTH for the ranged (O5) burst: Extended_Burst_Length ranged
	 * count once the OLT sent one, else the default below.
	 */
	uint16_t boh_ranged_len;
	/* USF_BURST_HDR_SETUP.LENGTH for the pre-ranged (O3/O4) burst: the
	 * default below until an Extended_Burst_Length gives its pre-ranged
	 * count. Kept so a broadcast POPUP (O6 -> O4) can go back to it.
	 */
	uint16_t boh_preranged_len;
	int eqd_applied;	/* set_eqd() ran: bursts use the ranged length */

	/* Alloc-ID (T-CONT) CAM row bookkeeping (gpon_hw.c's own
	 * "sequential pool from row 0" policy, confirmed exactly against
	 * the capture's five Assign_Alloc-ID rows 0..4, in arrival
	 * order) -- bit i set means row i is currently allocated. The
	 * default/OMCC row (NJ_GPON_HW_ALLOC_ROW_DEFAULT) is tracked in the
	 * same bitmap so nj_gpon_verb_deactivate() clears everything with
	 * one loop.
	 */
	uint32_t alloc_used;
	uint16_t alloc_id_values[32];	/* row -> assigned Alloc-ID (32 = NJ_GPON_HW_ALLOC_ROWS, the
					 * table's own 5-bit index width) -- for the dedup below
					 */

	/* The one downstream GEM port row implemented here (the port
	 * Configure_Port-ID names, always NJ_GPON_HW_GEM_ROW_PRIMARY --
	 * row 64 is the only one ever observed in use). Additional GEM ports an
	 * OMCI-driven Encrypted_Port-ID names for a DIFFERENT Port-ID are a
	 * documented gap (see nj_gpon_hw_gem_port_encrypted() below) --
	 * those never touch gem_port_id/gem_port_active.
	 */
	uint16_t gem_port_id;
	int gem_port_active;

	unsigned int ploam_rx_count;
	unsigned int ploam_tx_count;
	unsigned int ploam_us_dropped;	/* not pushed: the upstream queue stayed full */

	uint32_t eqd_multframe;
	uint32_t eqd_inframe;

	/* USF_MIN_RESP_DELAY as read by the last USF_EQ_DELAY write, and the
	 * snapshot of the last write a Ranging_Time caused (debug only,
	 * the state in /proc/nijika_pon): the delay bits it carried, that register value and
	 * the MULTFRAME/INFRAME written.
	 */
	uint32_t eqd_min_resp;
	struct nj_gpon_ranging_dbg rng;

	/* The last DSK_SWITCH_FRAME value armed, and whether one has
	 * been armed at all yet -- hw_switch_key()'s own dedup guard.
	 */
	uint32_t key_switch_superframe;
	int key_switch_armed;

	/* The downstream frame count the last BER_Interval PLOAM carried
	 * (G.984.3 clause 9.2.3.18) -- gpon_isr.c decodes and stores it
	 * here; a timer of gpon.c reads it back to (re)arm the
	 * REI-send period. 0 = none received yet this activation.
	 */
	uint32_t ber_interval_frames;

	int tx_disabled;	/* the laser is held off for O7 */

	/* The data GEM ports of bridge.c by row, and each GEM port that the OLT encrypts.
	 * That message can come before the port is made.
	 */
	struct { u16 gem; u8 type; } data_port[64];
	u32 crypt[4096 / 32];
};

static struct nj_gpon_hw_state nj_gpon_hw;

/* Fixed CAM rows/indices this driver uses -- single-sample constants from
 * the one activation capture available; a box that ever needs a second
 * GEM port row or a different default Alloc-ID row would need this
 * generalized -- not attempted here.
 */
#define NJ_GPON_HW_GEM_ROW_PRIMARY	64U
#define NJ_GPON_HW_ALLOC_ROW_DEFAULT	16U
#define NJ_GPON_HW_ALLOC_ROWS		32U

/* One upstream GTC frame is 155520 bits at 1.24416 Gb/s over 125 us
 * (1.24416e9 * 125e-6 = 155520) -- a given constant of the GPON upstream
 * rate, not derived here.
 */
#define NJ_GPON_HW_US_FRAME_BITS	155520UL

void nj_gpon_hw_reset(void)
{
	memset(&nj_gpon_hw, 0, sizeof(nj_gpon_hw));
}

/* ---- struct nj_gpon_fsm_ops leaves ---- */

/* G.984.3 10.2.2 g): in Emergency Stop (O7) the laser is off. The MAC does not show that
 * it stops to send in O7, so the line of the module follows the state: off in O7, on again
 * with any other state after it. Not in O1, O2 and O6: there the MAC has no grant to
 * answer, and the laser needs a time to come back that the window of O6 (100 ms) does not
 * have.
 */
static void hw_tx_gate(enum nj_gpon_state state)
{
	int want = state == NJ_GPON_STATE_O7;

	if (want == nj_gpon_hw.tx_disabled)
		return;
	nj_gpon_tx_disable(want);
	nj_gpon_hw.tx_disabled = want;
}

static void hw_set_state(void *ctx, enum nj_gpon_state state)
{
	uint32_t reg = nj_switch_read(NJ_GPON_DSF_ONU_STATE_OFF);

	(void)ctx;
	reg = NJ_GPON_DSF_ONU_STATE_ACTIVATION_STATE_SET(reg, (uint32_t)state);
	nj_switch_write(NJ_GPON_DSF_ONU_STATE_OFF, reg);
	hw_tx_gate(state);
}

static void hw_release_rows(void);

/* The ONU-ID goes to both registers before the state is written, and to row 16 of the
 * Alloc-IDs: the Alloc-ID of the OMCI channel is the ONU-ID.
 *
 * The broadcast ID gives the ONU-ID up. Then all rows of this activation go too (G.984.3
 * 9.2.3.5): a row that stays would answer the grants of another ONU.
 */
static void hw_set_onu_id(void *ctx, uint8_t onu_id)
{
	uint32_t reg;

	(void)ctx;

	/* Released on a discard (broadcast), and also before our own
	 * Assign_ONU-ID writes its row: an activation starts from an empty
	 * table, whatever an earlier state left recorded. A row placed
	 * before this ONU held an ONU-ID cannot be ours (G.984.3 5.5.3: every
	 * assignment is lost with the ONU-ID), and kept it would answer
	 * grants for another ONU. Normally there is nothing to release here,
	 * and the release then writes nothing.
	 */
	hw_release_rows();

	reg = nj_switch_read(NJ_GPON_DSF_ONU_STATE_OFF);
	reg = NJ_GPON_DSF_ONU_STATE_ASSIGNED_ONU_ID_SET(reg, onu_id);
	nj_switch_write(NJ_GPON_DSF_ONU_STATE_OFF, reg);

	reg = nj_switch_read(NJ_GPON_USF_ONU_ID_OFF);
	reg = NJ_GPON_USF_ONU_ID_TX_ONU_ID_SET(reg, onu_id);
	nj_switch_write(NJ_GPON_USF_ONU_ID_OFF, reg);

	/* A row whose write did not complete is not recorded as written:
	 * the release would then delete a row this layer never placed. The
	 * ONU-ID is also recorded as the row's Alloc-ID, so an
	 * Assign_Alloc-ID for the ONU-ID itself (some OLTs send one) dedups
	 * onto this row instead of taking a pool row, which would shift every
	 * later Alloc-ID off the row its T-CONT index uses.
	 */
	if (onu_id != NJ_GPON_ONU_ID_BROADCAST) {
		if (nj_cam(NJ_CAM_ALLOC, NJ_CAM_WRITE, NJ_GPON_HW_ALLOC_ROW_DEFAULT, onu_id, NULL))
			NJ_GPON_HW_WARN("Alloc-ID row %u (ONU-ID %u): CAM write not done\n",
					 NJ_GPON_HW_ALLOC_ROW_DEFAULT, (unsigned int)onu_id);
		else {
			nj_gpon_hw.alloc_used |= (1U << NJ_GPON_HW_ALLOC_ROW_DEFAULT);
			nj_gpon_hw.alloc_id_values[NJ_GPON_HW_ALLOC_ROW_DEFAULT] = onu_id;
		}
	}
}

/* The equalization delay: the delay of the OLT in bits plus DELAY_HI << 7, split into whole
 * upstream frames and the rest. Before ranging the delay is 0 or the pre-assigned one.
 *
 * Evidence: the capture has 227172 bits with DELAY_HI 290, and the register got 1 frame and
 * 108772 bits (71652 + 37120). Before ranging it got 0 and 37120. The added part goes in
 * before the division, so that the rest is always below one frame.
 *
 * Only one fibre length is in the capture, so the part with the frames is proven for that
 * one only.
 */
static void hw_apply_eqd(uint32_t eqd_bits)
{
	uint32_t min_delay, min_delay1;
	uint32_t total, multframe, inframe;
	uint32_t reg;

	min_delay = nj_switch_read(NJ_GPON_USF_MIN_RESP_DELAY_OFF);
	min_delay1 = NJ_GPON_USF_MIN_RESP_DELAY_DELAY_HI_GET(min_delay);

	total = eqd_bits + (min_delay1 << 7);
	multframe = total / (uint32_t)NJ_GPON_HW_US_FRAME_BITS;
	inframe = total % (uint32_t)NJ_GPON_HW_US_FRAME_BITS;

	nj_gpon_hw.eqd_multframe = multframe;
	nj_gpon_hw.eqd_inframe = inframe;
	nj_gpon_hw.eqd_min_resp = min_delay;

	reg = 0;
	reg = NJ_GPON_USF_EQ_DELAY_FRAMES_SET(reg, multframe);
	reg = NJ_GPON_USF_EQ_DELAY_EQD_SET(reg, inframe);
	nj_switch_write(NJ_GPON_USF_EQ_DELAY_OFF, reg);
}

/* Burst overhead: USF_BURST_HDR_SETUP.LENGTH bytes per burst, the OLT pattern byte then its
 * 3 delimiter bytes in USF_BURST_HDR_BYTE. Checked against two OLTs on the device:
 * guard 32 bits, no type 1/2 preamble, Extended_Burst_Length 0x29/0x12 gave
 * USF_BURST_HDR_SETUP.LENGTH 0x30 (pre-ranged) and 0x19 (ranged) = count + 4 + 3; the other
 * OLT pre-ranged count gave 0x39. Before any Extended_Burst_Length the
 * length is 0x0c on both.
 *
 * Without an Extended_Burst_Length the length is 12 bytes before and after
 * ranging: the 96-bit total overhead G.984.3 9.2.3.20 refers to (G.984.2
 * Appendix I at 1244 Mbit/s), which is also what the stock GPON module
 * uses when no such message came. Both our OLTs send one, so the ranged
 * value used to be ISP1's count (0x19) and nobody saw it.
 */
#define NJ_GPON_HW_BOH_LEN_WIDE	0x0cU	/* no Extended_Burst_Length yet */
#define NJ_GPON_HW_BOH_LEN_RANGED	0x0cU	/* ranged, no Extended_Burst_Length seen */
/* LENGTH is an 8-bit field. 252 is the largest burst overhead the stock
 * driver accepts; a longer request is cut there rather than wrapped.
 */
#define NJ_GPON_HW_BOH_LEN_MAX	252U

static void hw_write_boh(uint32_t len)
{
	uint32_t boh_cfg = 0;
	unsigned int i;

	if (len > NJ_GPON_HW_BOH_LEN_MAX)
		len = NJ_GPON_HW_BOH_LEN_MAX;
	boh_cfg = NJ_GPON_USF_BURST_HDR_SETUP_REPEAT_SET(boh_cfg, 8U);
	boh_cfg = NJ_GPON_USF_BURST_HDR_SETUP_LENGTH_SET(boh_cfg, len);
	nj_switch_write(NJ_GPON_USF_BURST_HDR_SETUP_OFF, boh_cfg);
	for (i = 0; i < 9U; i++)
		nj_switch_write(NJ_GPON_USF_BURST_HDR_BYTE(i), nj_gpon_hw.boh_pattern);
	for (i = 0; i < 3U; i++)
		nj_switch_write(NJ_GPON_USF_BURST_HDR_BYTE(9U + i), nj_gpon_hw.boh_delimiter[i]);
}

/* The burst overhead an Extended_Burst_Length count makes: the fixed bytes
 * plus the type 3 preamble, at most 128 bytes in all (G.984.3 9.2.3.20 note
 * 2, "the maximum length of the entire burst mode overhead is 128 bytes").
 * No lower bound is applied: the count is the OLT's to choose and the
 * standard sets none, only that the OLT makes the total a whole number of
 * bytes; the 12 bytes of the no-message default are not a floor on it.
 */
#define NJ_GPON_HW_BOH_LEN_EXT_MAX	128U

static uint16_t hw_ext_total(uint8_t type3_bytes)
{
	unsigned int total = nj_gpon_hw.boh_fixed_bytes + (unsigned int)type3_bytes;

	return (uint16_t)(total > NJ_GPON_HW_BOH_LEN_EXT_MAX ? NJ_GPON_HW_BOH_LEN_EXT_MAX : total);
}

static void hw_set_ext_burst_length(uint8_t pre_ranged_bytes, uint8_t ranged_bytes)
{
	if (!nj_gpon_hw.boh_valid)
		return;	/* no Upstream_Overhead yet: nothing to extend */
	nj_gpon_hw.boh_ranged_len = hw_ext_total(ranged_bytes);
	nj_gpon_hw.boh_preranged_len = hw_ext_total(pre_ranged_bytes);
	if (nj_gpon_hw.eqd_applied)
		hw_write_boh(nj_gpon_hw.boh_ranged_len);
	else
		hw_write_boh(nj_gpon_hw.boh_preranged_len);
}

/* hw_apply_eqd() for an EqD that came from a Ranging_Time message, keeping
 * what it wrote for the state in /proc/nijika_pon.
 */
static void hw_apply_ranging_eqd(uint32_t eqd_bits)
{
	hw_apply_eqd(eqd_bits);
	nj_gpon_hw.rng.valid = 1U;
	nj_gpon_hw.rng.eqd_bits = eqd_bits;
	nj_gpon_hw.rng.min_resp_delay = nj_gpon_hw.eqd_min_resp;
	nj_gpon_hw.rng.multframe = nj_gpon_hw.eqd_multframe;
	nj_gpon_hw.rng.inframe = nj_gpon_hw.eqd_inframe;
}

static void hw_set_eqd(void *ctx, uint32_t eqd_bits)
{
	(void)ctx;

	hw_apply_ranging_eqd(eqd_bits);

	/* Ranged bursts: the Extended_Burst_Length ranged count when the OLT
	 * sent one, else the default length (see hw_write_boh()).
	 */
	nj_gpon_hw.eqd_applied = 1;
	if (nj_gpon_hw.boh_valid)
		hw_write_boh(nj_gpon_hw.boh_ranged_len);
}

/* Caches the OLT pattern/delimiter bytes and the fixed part of each burst
 * (guard, type 1/2 preamble, delimiter), then writes the pre-ranging burst
 * overhead, BEFORE the O2->O3 transition (gpon_fsm.c calls
 * set_upstream_overhead() before set_state()). An Extended_Burst_Length
 * from the OLT lengthens it later (hw_set_ext_burst_length()).
 */
static void hw_set_upstream_overhead(void *ctx, uint8_t guard_bits, uint8_t type1_preamble_bits,
				      uint8_t type2_preamble_bits, uint8_t type3_pattern,
				      const uint8_t delimiter[3], uint16_t preassigned_delay,
				      uint8_t power_level_mode)
{
	(void)ctx;
	(void)power_level_mode;

	nj_gpon_hw.boh_pattern = type3_pattern;
	memcpy(nj_gpon_hw.boh_delimiter, delimiter, 3U);
	nj_gpon_hw.boh_valid = 1;
	nj_gpon_hw.boh_fixed_bytes = (uint8_t)((guard_bits + type1_preamble_bits +
						 type2_preamble_bits + 7U) / 8U + 3U);
	nj_gpon_hw.boh_ranged_len = NJ_GPON_HW_BOH_LEN_RANGED;
	nj_gpon_hw.boh_preranged_len = NJ_GPON_HW_BOH_LEN_WIDE;
	nj_gpon_hw.eqd_applied = 0;

	hw_write_boh(nj_gpon_hw.boh_preranged_len);

	nj_switch_write(NJ_GPON_DSF_SETUP_OFF, nj_switch_read(NJ_GPON_DSF_SETUP_OFF));

	/* USF_EQ_DELAY is ALSO written here, before any ranging. G.984.3
	 * clause 9.2.3.1 lets the OLT pre-assign the equalization delay in
	 * Upstream_Overhead (units of 32 bytes, so 256 bits each); the FSM
	 * hands over 0 when the OLT did not enable it. The OLT then computes
	 * the Ranging_Time delay on the assumption that this ONU already
	 * applied the pre-assigned value, so ignoring it shifts every ranged
	 * burst by that amount. With no pre-assigned delay only the formula's
	 * own additive DELAY_HI term lands in the register (hw_apply_eqd()'s
	 * own comment has the evidence and why this is a second confirming
	 * data point, not a coincidence).
	 */
	hw_apply_eqd((uint32_t)preassigned_delay * 32U * 8U);
}

/* How long a reply waits for room in the upstream queue: 1 ms, eight
 * upstream frames. The queue drains one message per PLOAMu the OLT
 * grants, so a full queue that does not move in 1 ms is an OLT that
 * stopped granting, and waiting longer only keeps interrupts off (the
 * caller holds the lock of gpon.c). The poll step is 5 us.
 */
#define NJ_GPON_HW_US_PLOAM_WAIT_US	1000U
#define NJ_GPON_HW_US_PLOAM_STEP_US	5U

/* Pushes msg into the urgent queue: 0 when it was queued, -EBUSY when the
 * queue stayed full for the whole wait (the message is then counted in
 * ploam_us_dropped and not sent).
 */
static int hw_push_us_ploam(const struct nj_gpon_ploam *msg)
{
	uint16_t words[6];
	uint32_t ind;
	unsigned int i;

	nj_gpon_ploam_pack_words(msg, words);

	/* NJ_GPON_PLOAM_TYPE_REPLY (gpon_hw.h) is the one MSG_TYPE value
	 * every software-driven reply this driver sends at run time uses
	 * (Acknowledge, Encryption_Key, Password) -- the three autonomous-
	 * hardware messages (Serial_Number_ONU, Dying_Gasp, No_Message) are
	 * pre-armed once by nj_gpon_init_apply(), never through this path.
	 */
	ind = 0;
	ind = NJ_GPON_USF_PLOAM_TX_CTL_MSG_TYPE_SET(ind, NJ_GPON_PLOAM_TYPE_REPLY);
	nj_switch_write(NJ_GPON_USF_PLOAM_TX_CTL_OFF, ind);

	/* MSG_TYPE 1 is the urgent queue (the PLOAMu counters count every
	 * reply there, us_ploam_cpu_urgent), so URGENT_FULL is the bit that
	 * says whether a push would land. A push into a full queue is lost
	 * without a trace; one that cannot be queued in the bound is counted
	 * instead (/proc/nj_gpon/ploam, ploam_us_dropped). The OLT repeats what it
	 * does not see answered, and deactivates an ONU that stays silent.
	 */
	if (nj_switch_wait(NJ_GPON_USF_PLOAM_TX_CTL_OFF, NJ_GPON_USF_PLOAM_TX_CTL_URGENT_FULL, 0U,
			 NJ_GPON_HW_US_PLOAM_STEP_US, NJ_GPON_HW_US_PLOAM_WAIT_US, NULL)) {
		nj_gpon_hw.ploam_us_dropped++;
		NJ_GPON_HW_WARN("upstream PLOAM type 0x%02x not sent: queue full for %u us\n",
				 msg->type, NJ_GPON_HW_US_PLOAM_WAIT_US);
		return -EBUSY;
	}

	for (i = 0; i < NJ_GPON_US_PLOAM_WORDS; i++)
		nj_switch_write(NJ_GPON_USF_PLOAM_TX_WORD(i), words[i]);

	ind = NJ_GPON_USF_PLOAM_TX_CTL_PUSH_SET(ind, 1);
	nj_switch_write(NJ_GPON_USF_PLOAM_TX_CTL_OFF, ind);

	nj_gpon_hw.ploam_tx_count++;
	nj_gpon_note_ploam(1U, msg);
	return 0;
}

static void hw_send_us_ploam(void *ctx, const struct nj_gpon_ploam *msg)
{
	(void)ctx;
	(void)hw_push_us_ploam(msg);
}

/* The timers are in gpon.c, which looks at the state after each event. */
static void hw_start_to1(void *ctx) { (void)ctx; }
static void hw_stop_to1(void *ctx) { (void)ctx; }
static void hw_start_to2(void *ctx) { (void)ctx; }
static void hw_stop_to2(void *ctx) { (void)ctx; }

/* The MAC lights the laser in its time slots. The line of the module: hw_tx_gate(). */
static void hw_laser_enable(void *ctx, int enable) { (void)ctx; (void)enable; }

/* The PON port of the switch is open in O5 only: with a limit of 0 each frame to it is too
 * long and is dropped. The sequence is the one of the capture.
 */
static void hw_link_force_up(void *ctx, int up)
{
	(void)ctx;

	if (!up) {
		nj_switch_write(NJ_MAX_FRAME_1, 0);
		return;
	}
	nj_switch_write(NJ_MAX_FRAME_1, 2031);
	nj_switch_write(NJ_PON_PORT_MAX_FRAME, 3);
	nj_switch_write(NJ_PON_PORT_MAX_FRAME, 3);
}

/* Loads a key. The place is set with bit 14 of DSK_SWITCH_ARM, which is 1 for the key in use
 * and 0 for the next one. The SLOT bit of DSK_KEY_LOAD stays 0 in the capture for both.
 */
static void hw_load_key(void *ctx, unsigned int slot, const uint8_t key[16])
{
	uint32_t reg;
	unsigned int i;

	(void)ctx;

	/* A key for the next switch makes the switch time the OLT gave for
	 * the one before it meaningless (G.984.3 clause 12.4: the previous
	 * superframe number is discarded, a new Key_Switching_Time follows).
	 * The MAC flips when the downstream superframe counter equals
	 * DSK_SWITCH_FRAME, so a time still waiting there would put the new
	 * key in use at a superframe the OLT does not mean for it. Moved to a
	 * superframe that has just gone by, which the counter does not reach
	 * again for about 37 h (30 bits of 125 us) and which the next
	 * Key_Switching_Time replaces. Only when one is waiting: a first key
	 * writes nothing here, as in the stock trace. Before the key words, so
	 * nothing is armed while they are being loaded.
	 */
	if (slot == NJ_GPON_DSK_SLOT_NEXT && nj_gpon_hw.key_switch_armed) {
		uint32_t now = NJ_GPON_DSF_SUPERFRAME_COUNT_GET(nj_switch_read(NJ_GPON_DSF_SUPERFRAME_OFF));

		nj_switch_write(NJ_GPON_DSK_SWITCH_FRAME_OFF,
			      NJ_GPON_DSK_SWITCH_FRAME_SUPERFRAME_SET(0, now - 1U));
		nj_gpon_hw.key_switch_armed = 0;
	}

	reg = 0;
	if (slot == NJ_GPON_DSK_SLOT_CURRENT)
		reg |= (1U << 14);	/* ACTIVE_SLOT, DSK_SWITCH_ARM -- see comment above */
	nj_switch_write(NJ_GPON_DSK_SWITCH_ARM_OFF, reg);
	reg = NJ_GPON_DSK_SWITCH_ARM_ARM_SET(reg, 1);
	nj_switch_write(NJ_GPON_DSK_SWITCH_ARM_OFF, reg);

	for (i = 0; i < NJ_GPON_DSK_KEY_WORDS; i++) {
		uint16_t word = ((uint16_t)key[2U * i] << 8) | (uint16_t)key[2U * i + 1U];
		uint32_t ind = 0;

		nj_switch_write(NJ_GPON_DSK_KEY_WORD_OFF,
			      NJ_GPON_DSK_KEY_WORD_KEY_BITS_SET(0, word));

		ind = NJ_GPON_DSK_KEY_LOAD_WORD_INDEX_SET(ind, i);
		nj_switch_write(NJ_GPON_DSK_KEY_LOAD_OFF, ind);
		ind = NJ_GPON_DSK_KEY_LOAD_WRITE_REQ_SET(ind, 1);
		nj_switch_write(NJ_GPON_DSK_KEY_LOAD_OFF, ind);

		/* The next word goes into the same DSK_KEY_WORD register, so
		 * this one has to be taken first: WRITE_DONE, with the bound
		 * of every CAM poll. A word lost here leaves a key the OLT
		 * never sent, and every encrypted port undecryptable from the
		 * switch on; the log says which word.
		 */
		if (nj_switch_wait(NJ_GPON_DSK_KEY_LOAD_OFF, NJ_GPON_DSK_KEY_LOAD_WRITE_DONE,
				 NJ_GPON_DSK_KEY_LOAD_WRITE_DONE, 1, 1000, NULL))
			NJ_GPON_HW_WARN("key slot %u word %u: load not done\n", slot, i);
	}

	/* A key loaded for the next switch replaces the one a Key_Switching_Time
	 * may already have armed for (G.984.3 clause 12.4): the next
	 * Key_Switching_Time is written whatever its value.
	 */
	if (slot == NJ_GPON_DSK_SLOT_NEXT)
		nj_gpon_hw.key_switch_armed = 0;
}

/* A fresh AES key per Request_Key (G.984.3 clause 12.3, "cryptographically
 * unpredictable"), from the kernel RNG, which this interrupt-context caller
 * can use as it is. A request before the pool is initialised still gets a
 * key, logged once: the alternative, no key, would make the OLT ask again
 * and then deactivate the ONU.
 */
static void hw_new_key(void *ctx, uint8_t key[16])
{
	(void)ctx;
	if (!rng_is_initialized())
		pr_warn_once("nj_gpon_hw: AES key drawn before the kernel RNG is initialised\n");
	get_random_bytes(key, NJ_GPON_AES_KEY_BYTES);
}

/* The OLT sends the time three times. It is written only when it is a new one. */
static void hw_switch_key(void *ctx, uint32_t switch_superframe)
{
	(void)ctx;

	if (nj_gpon_hw.key_switch_armed && nj_gpon_hw.key_switch_superframe == switch_superframe)
		return;

	nj_switch_write(NJ_GPON_DSK_SWITCH_FRAME_OFF,
		      NJ_GPON_DSK_SWITCH_FRAME_SUPERFRAME_SET(0, switch_superframe));
	nj_gpon_hw.key_switch_superframe = switch_superframe;
	nj_gpon_hw.key_switch_armed = 1;
}

static void hw_flush_us_ploam_buf(void *ctx)
{
	uint32_t reg;

	(void)ctx;

	/* Bit 4 off and on again, as in the capture (0x13, 0x03, 0x13) */
	reg = nj_switch_read(NJ_GPON_USF_PLOAM_TX_SETUP_OFF);
	nj_switch_write(NJ_GPON_USF_PLOAM_TX_SETUP_OFF, NJ_GPON_USF_PLOAM_TX_SETUP_FLUSH_SET(reg, 0));
	reg = nj_switch_read(NJ_GPON_USF_PLOAM_TX_SETUP_OFF);
	nj_switch_write(NJ_GPON_USF_PLOAM_TX_SETUP_OFF, NJ_GPON_USF_PLOAM_TX_SETUP_FLUSH_SET(reg, 1));
}

/* A broadcast POPUP (O6 -> O4): the ONU is ranged again, so the burst
 * goes back to what hw_set_upstream_overhead() and the last
 * Extended_Burst_Length set for O3/O4, and USF_EQ_DELAY back to the
 * pre-assigned delay alone. A later Extended_Burst_Length then sets the
 * pre-ranged length, and the next Ranging_Time the ranged one, as in the
 * first activation. Nothing to restore before any Upstream_Overhead.
 */
static void hw_set_preranged(void *ctx, uint16_t preassigned_delay)
{
	(void)ctx;

	if (!nj_gpon_hw.boh_valid)
		return;
	nj_gpon_hw.eqd_applied = 0;
	hw_write_boh(nj_gpon_hw.boh_preranged_len);
	hw_apply_eqd((uint32_t)preassigned_delay * 32U * 8U);
}

static const struct nj_gpon_fsm_ops nj_gpon_hw_ops_table = {
	.set_state = hw_set_state,
	.set_onu_id = hw_set_onu_id,
	.set_eqd = hw_set_eqd,
	.set_upstream_overhead = hw_set_upstream_overhead,
	.send_us_ploam = hw_send_us_ploam,
	.start_to1 = hw_start_to1,
	.stop_to1 = hw_stop_to1,
	.start_to2 = hw_start_to2,
	.stop_to2 = hw_stop_to2,
	.laser_enable = hw_laser_enable,
	.new_key = hw_new_key,
	.load_key = hw_load_key,
	.switch_key = hw_switch_key,
	.link_force_up = hw_link_force_up,
	.flush_us_ploam_buf = hw_flush_us_ploam_buf,
	.set_preranged = hw_set_preranged,
};

const struct nj_gpon_fsm_ops *nj_gpon_hw_ops(void)
{
	return &nj_gpon_hw_ops_table;
}

/* The second and third copy of a Ranging_Time write the delay again, and nothing else. */
void nj_gpon_hw_eqd_rewrite(uint32_t eqd_bits)
{
	hw_apply_ranging_eqd(eqd_bits);
}

/* ---- GEM port / Alloc-ID / Acknowledge -- not FSM ops, called directly
 * by gpon_isr.c's own PLOAM dispatch for the message types
 * gpon_fsm.c documents as out of its own scope.
 */

void nj_gpon_hw_ack_send(uint8_t onu_id, const struct nj_gpon_ploam *acked)
{
	uint8_t content9[9];
	struct nj_gpon_ploam reply;

	/* The first 9 bytes of the message that is acknowledged (G.984.3 9.2.4.9) */
	content9[0] = acked->onu_id;
	content9[1] = acked->type;
	memcpy(&content9[2], acked->content, 7U);

	nj_gpon_encode_acknowledge(onu_id, acked->type, content9, &reply);
	hw_send_us_ploam(NULL, &reply);
}

static int hw_omci_port_write(u32 type, uint16_t gem_port_id)
{
	int rc = nj_cam(NJ_CAM_GEM, NJ_CAM_WRITE, NJ_GPON_HW_GEM_ROW_PRIMARY, gem_port_id, NULL);

	nj_switch_write(NJ_GEM_TYPE(NJ_GPON_HW_GEM_ROW_PRIMARY), type);
	return rc;
}

/* Configure_Port-ID: the GEM port of the OMCI channel, always row 64. The row is written
 * with each of the three copies of the message, the upstream side and the queue only with
 * the first one, as in the capture.
 */
void nj_gpon_hw_gem_port_configure(uint16_t gem_port_id, int activate)
{
	int already = nj_gpon_hw.gem_port_active && nj_gpon_hw.gem_port_id == gem_port_id;

	/* When the write is not done, all stays as it was: the next copy writes again. */
	if (hw_omci_port_write(activate ? NJ_GEM_TYPE_OMCI : 0, gem_port_id)) {
		NJ_GPON_HW_WARN("GEM port 0x%03x: row not written\n", gem_port_id);
		return;
	}
	if (!already || !activate) {
		nj_switch_write(NJ_US_GEM_PORT(NJ_GPON_HW_GEM_ROW_PRIMARY),
				activate ? gem_port_id : 0);
		nj_switch_write(NJ_OMCI_QUEUE_ON, activate ? 1 : 0);
	}
	nj_gpon_hw.gem_port_id = gem_port_id;
	nj_gpon_hw.gem_port_active = activate;
}

static u32 data_port_type(unsigned int row)
{
	u16 gem = nj_gpon_hw.data_port[row].gem;

	return nj_gpon_hw.data_port[row].type |
	       (nj_gpon_hw.crypt[gem / 32] & BIT(gem % 32) ? NJ_GEM_TYPE_DECRYPT : 0);
}

/* A data GEM port into its row, type 0 takes it out. The type is off before the row changes. */
int nj_gpon_hw_data_port(unsigned int row, u16 gem, u8 type)
{
	int rc;

	if (row >= ARRAY_SIZE(nj_gpon_hw.data_port) || gem > NJ_CAM_ID)
		return -EINVAL;
	nj_switch_write(NJ_GEM_TYPE(row), 0);
	rc = nj_cam(NJ_CAM_GEM, type ? NJ_CAM_WRITE : NJ_CAM_CLEAR, row, gem, NULL);
	nj_gpon_hw.data_port[row].gem = gem;
	nj_gpon_hw.data_port[row].type = rc ? 0 : type;
	if (!rc && type)
		nj_switch_write(NJ_GEM_TYPE(row), data_port_type(row));
	return rc;
}

/* Encrypted_Port-ID for a data GEM port */
static void data_port_encrypted(u16 gem, bool encrypted)
{
	unsigned int row;

	if (encrypted)
		nj_gpon_hw.crypt[gem / 32] |= BIT(gem % 32);
	else
		nj_gpon_hw.crypt[gem / 32] &= ~BIT(gem % 32);
	for (row = 0; row < ARRAY_SIZE(nj_gpon_hw.data_port); row++)
		if (nj_gpon_hw.data_port[row].type && nj_gpon_hw.data_port[row].gem == gem)
			nj_switch_write(NJ_GEM_TYPE(row), data_port_type(row));
}

/* The OLT says it again after the next activation */
static void data_ports_plain(void)
{
	unsigned int row;

	for (row = 0; row < ARRAY_SIZE(nj_gpon_hw.data_port); row++)
		if (nj_gpon_hw.data_port[row].type &&
		    data_port_type(row) != nj_gpon_hw.data_port[row].type)
			nj_switch_write(NJ_GEM_TYPE(row), nj_gpon_hw.data_port[row].type);
	memset(nj_gpon_hw.crypt, 0, sizeof(nj_gpon_hw.crypt));
}

/* Encrypted_Port-ID. For the OMCI channel the type gets the bit that decrypts, and the capture
 * reads the row first. False: it is a data GEM port.
 */
bool nj_gpon_hw_gem_port_encrypted(uint16_t gem_port_id, int encrypted)
{
	if (!nj_gpon_hw.gem_port_active || gem_port_id != nj_gpon_hw.gem_port_id) {
		data_port_encrypted(gem_port_id & NJ_CAM_ID, encrypted);
		return false;
	}
	if (nj_cam(NJ_CAM_GEM, NJ_CAM_READ, NJ_GPON_HW_GEM_ROW_PRIMARY, 0, NULL) ||
	    hw_omci_port_write(NJ_GEM_TYPE_OMCI | (encrypted ? NJ_GEM_TYPE_DECRYPT : 0),
			       gem_port_id))
		NJ_GPON_HW_WARN("GEM port 0x%03x: row not written\n", gem_port_id);
	return true;
}

/* The row of an Alloc-ID, or -1. */
static int hw_alloc_id_find(uint16_t alloc_id)
{
	unsigned int row;

	for (row = 0; row < NJ_GPON_HW_ALLOC_ROWS; row++)
		if ((nj_gpon_hw.alloc_used & (1U << row)) && nj_gpon_hw.alloc_id_values[row] == alloc_id)
			return (int)row;
	return -1;
}

/* The T-CONT that bridge.c may use for an Alloc-ID, or -1 */
int nj_gpon_hw_tcont(u16 alloc_id)
{
	int row = hw_alloc_id_find(alloc_id);

	return row == NJ_GPON_HW_ALLOC_ROW_DEFAULT ? -1 : row;
}

/* Assign_Alloc-ID: the first free row, without row 16. The second and third copy of the
 * message find the row and write nothing. Returns the row, or -1.
 */
int nj_gpon_hw_alloc_id_assign(uint16_t alloc_id)
{
	unsigned int row;
	int found = hw_alloc_id_find(alloc_id);

	if (found >= 0)
		return found;	/* already assigned -- no repeat CAM write */

	for (row = 0; row < NJ_GPON_HW_ALLOC_ROWS; row++) {
		if (row == NJ_GPON_HW_ALLOC_ROW_DEFAULT)
			continue;
		if (!(nj_gpon_hw.alloc_used & (1U << row)))
			break;
	}
	if (row == NJ_GPON_HW_ALLOC_ROWS)
		return -1;

	/* Not recorded unless the write completed: the next of the three
	 * copies the OLT sends then finds no row for this Alloc-ID and writes
	 * again, and the state in /proc/nijika_pon lists only Alloc-IDs in the CAM.
	 */
	if (nj_cam(NJ_CAM_ALLOC, NJ_CAM_WRITE, row, alloc_id, NULL)) {
		NJ_GPON_HW_WARN("Alloc-ID %u row %u: CAM write not done\n",
				 (unsigned int)alloc_id, row);
		return -1;
	}
	nj_gpon_hw.alloc_used |= (1U << row);
	nj_gpon_hw.alloc_id_values[row] = alloc_id;
	return (int)row;
}

/* Activation after a deactivation, in the order of the capture: O1 with no ONU-ID, then
 * O2, the key in use to 0, the interrupts of the framers bit by bit. The first activation
 * plays a recorded table before it (gpon.c).
 */
void nj_gpon_verb_activate(struct nj_gpon_fsm *fsm, bool held)
{
	static const unsigned int ds_mask_bits[] = { 10U, 9U, 8U, 3U, 2U, 1U, 0U };
	static const unsigned int us_mask_bits[] = { 2U, 7U, 5U };
	unsigned int i;
	uint32_t reg;

	nj_gpon_fsm_handle_event(fsm, &nj_gpon_hw_ops_table, NULL, NJ_GPON_EVENT_ACTIVATE, NULL);
	if (held) {
		/* The interrupts below still go on, so the message of the OLT that ends it is heard. */
		hw_set_state(NULL, NJ_GPON_STATE_O7);
		fsm->state = NJ_GPON_STATE_O7;
	} else {
		nj_gpon_fsm_handle_event(fsm, &nj_gpon_hw_ops_table, NULL, NJ_GPON_EVENT_LOS_CLEAR, NULL);
	}

	{
		uint8_t zero_key[16];

		memset(zero_key, 0, sizeof(zero_key));
		hw_load_key(NULL, NJ_GPON_DSK_SLOT_CURRENT, zero_key);
	}
	nj_switch_write(NJ_GPON_DSK_SWITCH_FRAME_OFF, 0U);
	nj_gpon_hw.key_switch_armed = 0;

	reg = nj_switch_read(NJ_GPON_DSF_IRQ_ENABLE_OFF);
	for (i = 0; i < sizeof(ds_mask_bits) / sizeof(ds_mask_bits[0]); i++) {
		reg |= (1U << ds_mask_bits[i]);
		nj_switch_write(NJ_GPON_DSF_IRQ_ENABLE_OFF, reg);
	}

	reg = nj_switch_read(NJ_GPON_USF_IRQ_ENABLE_OFF);
	for (i = 0; i < sizeof(us_mask_bits) / sizeof(us_mask_bits[0]); i++) {
		reg |= (1U << us_mask_bits[i]);
		nj_switch_write(NJ_GPON_USF_IRQ_ENABLE_OFF, reg);
	}
}

/* Assign_Alloc-ID with type 255 (G.984.3 9.2.3.9, "deallocate"): the OLT
 * takes that Alloc-ID back. Its CAM row is deleted with the same MODE=3
 * request that a deactivation uses, and the row is free for the
 * next assignment. The default (ONU-ID) row is never released here: it
 * belongs to the ONU-ID, not to an Assign_Alloc-ID. An Alloc-ID this
 * driver does not hold is not an error, the OLT repeats every message.
 * Returns the row released, or -1.
 */
int nj_gpon_hw_alloc_id_release(uint16_t alloc_id)
{
	unsigned int row;
	int rc;

	for (row = 0; row < NJ_GPON_HW_ALLOC_ROWS; row++) {
		if (row == NJ_GPON_HW_ALLOC_ROW_DEFAULT)
			continue;
		if ((nj_gpon_hw.alloc_used & (1U << row)) &&
		    nj_gpon_hw.alloc_id_values[row] == alloc_id)
			break;
	}
	if (row == NJ_GPON_HW_ALLOC_ROWS)
		return -1;

	rc = nj_cam(NJ_CAM_ALLOC, NJ_CAM_CLEAR, row, 0, NULL);
	if (rc) {
		/* Still held: the OLT repeats the deallocation, and the
		 * next copy deletes again.
		 */
		NJ_GPON_HW_WARN("Alloc-ID %u row %u: CAM delete not done\n",
				 (unsigned int)alloc_id, row);
		return -1;
	}
	nj_gpon_hw.alloc_used &= ~(1U << row);
	nj_gpon_hw.alloc_id_values[row] = 0;
	return (int)row;
}

/* Clears each row that this driver wrote, and closes the queue of the OMCI channel, in the
 * order of the capture. The first request that is not done ends it: the block does not
 * answer, and each more would cost 1 ms with interrupts off. Rows that are left stay
 * recorded, so the next release clears them.
 */
static void hw_release_rows(void)
{
	unsigned int row;
	int rc = 0;

	for (row = 0; !rc && row < NJ_GPON_HW_ALLOC_ROWS; row++) {
		if (!(nj_gpon_hw.alloc_used & (1U << row)))
			continue;
		rc = nj_cam(NJ_CAM_ALLOC, NJ_CAM_CLEAR, row, 0, NULL);
		if (!rc)
			nj_gpon_hw.alloc_used &= ~(1U << row);
	}
	data_ports_plain();
	if (nj_gpon_hw.gem_port_active) {
		if (!rc)
			rc = nj_cam(NJ_CAM_GEM, NJ_CAM_CLEAR, NJ_GPON_HW_GEM_ROW_PRIMARY, 0, NULL);
		nj_switch_write(NJ_GEM_TYPE(NJ_GPON_HW_GEM_ROW_PRIMARY), 0);
		nj_switch_write(NJ_US_GEM_PORT(NJ_GPON_HW_GEM_ROW_PRIMARY), 0);
		nj_switch_write(NJ_OMCI_QUEUE_ON, 0);
		if (!rc)
			nj_gpon_hw.gem_port_active = 0;
	}
	if (rc)
		NJ_GPON_HW_WARN("release: rows not cleared, Alloc-ID rows 0x%08x, GEM port %d\n",
				nj_gpon_hw.alloc_used, nj_gpon_hw.gem_port_active);
}

/* Deactivation by this side: straight to O1, with the write of the state + 1 before it as
 * in the capture, whose reason is not known.
 */
void nj_gpon_verb_deactivate(struct nj_gpon_fsm *fsm)
{
	const enum nj_gpon_state rest = NJ_GPON_STATE_O1;
	uint32_t reg;

	nj_switch_write(NJ_GPON_PONMAC_IRQ_ENABLE_OFF, 0U);
	nj_switch_write(NJ_GPON_DSF_IRQ_ENABLE_OFF, 0U);
	nj_switch_write(NJ_GPON_DSF_IRQ_ENABLE_OFF, 0U);
	nj_switch_write(NJ_GPON_PONMAC_IRQ_ENABLE_OFF, 0x22U);

	reg = nj_switch_read(NJ_GPON_DSF_ONU_STATE_OFF);
	nj_switch_write(NJ_GPON_DSF_ONU_STATE_OFF,
		       NJ_GPON_DSF_ONU_STATE_ACTIVATION_STATE_SET(reg, (uint32_t)fsm->state + 1U));
	reg = nj_switch_read(NJ_GPON_DSF_ONU_STATE_OFF);
	nj_switch_write(NJ_GPON_DSF_ONU_STATE_OFF,
		       NJ_GPON_DSF_ONU_STATE_ACTIVATION_STATE_SET(reg, (uint32_t)rest));

	hw_tx_gate(rest);

	/* The row teardown (hw_release_rows()), then the ONU-ID registers. */
	hw_set_onu_id(NULL, NJ_GPON_ONU_ID_BROADCAST);

	fsm->state = rest;
	fsm->onu_id = 0U;
}

void nj_gpon_get_ranging_dbg(struct nj_gpon_ranging_dbg *out)
{
	*out = nj_gpon_hw.rng;
}

unsigned int nj_gpon_get_alloc_ids(uint16_t *out, unsigned int max)
{
	unsigned int row, n = 0;

	for (row = 0; row < NJ_GPON_HW_ALLOC_ROWS && n < max; row++) {
		if (row == NJ_GPON_HW_ALLOC_ROW_DEFAULT)
			continue;
		if (nj_gpon_hw.alloc_used & (1U << row))
			out[n++] = nj_gpon_hw.alloc_id_values[row];
	}
	return n;
}

void nj_gpon_get_ploam_counts(unsigned int *rx, unsigned int *tx)
{
	*rx = nj_gpon_hw.ploam_rx_count;
	*tx = nj_gpon_hw.ploam_tx_count;
}

unsigned int nj_gpon_get_ploam_us_dropped(void)
{
	return nj_gpon_hw.ploam_us_dropped;
}

void nj_gpon_hw_note_ploam_rx(const struct nj_gpon_ploam *msg)
{
	nj_gpon_hw.ploam_rx_count++;
	nj_gpon_note_ploam(0U, msg);
}

void nj_gpon_hw_note_ber_interval(uint32_t interval_frames)
{
	nj_gpon_hw.ber_interval_frames = interval_frames;
}

uint32_t nj_gpon_hw_get_ber_interval_frames(void)
{
	return nj_gpon_hw.ber_interval_frames;
}

void nj_gpon_hw_send_us_ploam(const struct nj_gpon_ploam *msg)
{
	hw_send_us_ploam(NULL, msg);
}

int nj_gpon_hw_push_us_ploam(const struct nj_gpon_ploam *msg)
{
	return hw_push_us_ploam(msg);
}

/* One message leaves with each grant for PLOAM that the OLT gives. */
int nj_gpon_hw_us_ploam_left(unsigned int wait_us)
{
	return nj_switch_wait(NJ_GPON_USF_PLOAM_TX_CTL_OFF, NJ_GPON_USF_PLOAM_TX_CTL_URGENT_EMPTY,
			      NJ_GPON_USF_PLOAM_TX_CTL_URGENT_EMPTY, 100, wait_us, NULL);
}

/* Bit 0 of the filter: its table, which is empty, has the groups to drop. Without the bit it has
 * the groups to pass. The recorded start sets it.
 */
#define DS_MULTICAST_FILTER	0x704080
void nj_gpon_hw_drop_multicast(void)
{
	nj_switch_update(DS_MULTICAST_FILTER, BIT(0), 0);
}

/* Extended_Burst_Length (G.984.3 clause 9.2.3.20) content: the type 3
 * preamble byte counts before ranging and once ranged. Applied through
 * hw_set_ext_burst_length() (USF_BURST_HDR_SETUP.LENGTH = count + the fixed guard,
 * type 1/2 preamble and delimiter bytes).
 */
void nj_gpon_hw_ext_burst_length(uint8_t pre_ranged_preamble_bytes, uint8_t post_o5_preamble_bytes)
{
	hw_set_ext_burst_length(pre_ranged_preamble_bytes, post_o5_preamble_bytes);
}
