/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/odi_i2c.h, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-26: names, the comments on ODI OSS programs are out. */
/*
 * i2c.h -- byte access to the I2C block of the SoC, second port, which goes to the
 * optical module. Facts: docs/hw/gpon.md, "I2C to the module". The one write that is
 * possible is the page select, byte 127 of address 0x51.
 */
#ifndef NJ_I2C_H
#define NJ_I2C_H

#include <linux/types.h>

#define NJ_I2C_MASTER_SETUP    0x00023008u	/* I2C_MASTER_SETUP, port-1 instance */
#define NJ_I2C_WRITE_DATA      0x000000b4u	/* I2C_WRITE_DATA, port-1 instance: low byte is the byte to write */
#define NJ_I2C_BYTE_ADDR       0x000000bcu	/* I2C_BYTE_ADDR, port-1 instance: target byte address */
#define NJ_I2C_CMD             0x000000c4u	/* I2C_CMD, port-1 instance */
#define NJ_I2C_READ_DATA       0x000000ccu	/* I2C_READ_DATA, port-1 instance: low byte is the byte just read */

/* I2C_CMD bits (register id 44 in the table). */
#define NJ_I2C_CMD_START       0x00000001u	/* START -- write 1 to start */
#define NJ_I2C_CMD_WRITE       0x00000002u	/* WRITE -- 1 = write, 0 = read */
#define NJ_I2C_CMD_IN_PROGRESS 0x00000004u	/* IN_PROGRESS -- 1 while the transaction runs */
#define NJ_I2C_CMD_NOT_ACKED   0x00000008u	/* NOT_ACKED -- device did not acknowledge */

/* I2C_MASTER_SETUP fields. The decode is cross-checked against an
 * independent driver for a later chip of the same family; the values are
 * unchanged from the captured words. Both words carry data width and
 * memory-address width 0; what the other codes mean is not decoded.
 *   9:0    CLK_DIV, clock divider (0x13a in both words)
 *   11:10  data width code
 *   13:12  memory-address width code
 *   20:14  DEV_ADDR, the 7-bit bus address: 0x50 (A0h) or 0x51 (A2h)
 *   21, 25 set in both captured words; not decoded
 */
#define NJ_I2C_SETUP_CLK_DIV(v)	(((uint32_t)(v) & 0x3ffu) << 0)
#define NJ_I2C_SETUP_DATA_WIDTH(v)	(((uint32_t)(v) & 0x3u) << 10)
#define NJ_I2C_SETUP_MEM_ADDR_WIDTH(v)	(((uint32_t)(v) & 0x3u) << 12)
#define NJ_I2C_SETUP_DEV_ADDR(v)	(((uint32_t)(v) & 0x7fu) << 14)
#define NJ_I2C_SETUP_BIT21		(1u << 21)	/* set, not decoded */
#define NJ_I2C_SETUP_BIT25		(1u << 25)	/* set, not decoded */

#define NJ_I2C_SETUP_CLK_DIV_CAPTURED	0x13au
#define NJ_I2C_SETUP(dev_addr) \
	(NJ_I2C_SETUP_CLK_DIV(NJ_I2C_SETUP_CLK_DIV_CAPTURED) | \
	 NJ_I2C_SETUP_DATA_WIDTH(0) | NJ_I2C_SETUP_MEM_ADDR_WIDTH(0) | \
	 NJ_I2C_SETUP_DEV_ADDR(dev_addr) | NJ_I2C_SETUP_BIT21 | NJ_I2C_SETUP_BIT25)

/* The two I2C_MASTER_SETUP words the capture writes: SFF-8472 device address
 * A0h (identification: vendor name, part number) and A2h (DDMI:
 * temperature, voltage, bias current, Tx/Rx power).
 */
#define NJ_I2C_SEL_A0   NJ_I2C_SETUP(0x50)
#define NJ_I2C_SEL_A2   NJ_I2C_SETUP(0x51)

/* The values are the captured literals, bit for bit. */
_Static_assert(NJ_I2C_SEL_A0 == 0x0234013au, "I2C A0h setup word changed");
_Static_assert(NJ_I2C_SEL_A2 == 0x0234413au, "I2C A2h setup word changed");

/* Bound on the IN_PROGRESS poll: about 5 ms, 512 reads 10 us apart. The
 * longest run the capture shows was about 116 consecutive IN_PROGRESS
 * reads of the stock loop before the clear.
 */
#define NJ_I2C_POLL_DELAY_US	10u
#define NJ_I2C_POLL_US		5120u

/* SFF-8472 bus addresses and the page select byte: A2h byte 127 picks
 * which page the upper half of A2h (bytes 128-255) shows. It is the only
 * byte this driver set ever writes. The other pages belong to the laser
 * driver chip behind A2h (its calibration and look-up tables); a stray
 * write there could change how the laser is driven, so none is possible
 * from here.
 */
#define NJ_I2C_DEV_A0		0x50u
#define NJ_I2C_DEV_A2		0x51u
#define NJ_I2C_A2_PAGE_SELECT	0x7fu

/* Reads `n` sequential bytes starting at `addr` from the device `sel`
 * selects (NJ_I2C_SEL_A0/_A2, or NJ_I2C_SETUP() of any 7-bit address),
 * through the port-1 I2C indirect controller, one byte per captured
 * transaction. Returns 0 on success, -ETIMEDOUT if IN_PROGRESS never
 * cleared within NJ_I2C_POLL_US, -ENXIO if the device did not
 * acknowledge, -EINVAL for a run past byte 255.
 */
int nj_i2c_read_bytes(uint32_t sel, uint32_t addr, uint8_t *out, unsigned int n);

/* Writes one byte, `val`, at `addr` of the device `sel` selects. Only the
 * page select (NJ_I2C_SEL_A2, NJ_I2C_A2_PAGE_SELECT) is accepted; any
 * other target returns -EPERM without touching the controller. Otherwise
 * the same returns as nj_i2c_read_bytes().
 */
int nj_i2c_write_byte(uint32_t sel, uint32_t addr, uint8_t val);

#endif /* NJ_I2C_H */
