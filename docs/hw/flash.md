# Flash, boot slots and the .image file

Status words: see `README.md`. All facts here have the status `odi`. Source: ODI
OSS, commit `6aa82124`: `docs/FLASHING.md`, `image/`, `kernel/618/config`. The sizes of the
kernel and rootfs partitions are the same on the M110. The partition
table was also read on a unit of the user, see below.

## Partitions

8 MB SPI NOR. Its device name in the `mtdparts=` argument of U-Boot is `rtk_spi_nor_mtd` or
`physmap-flash`. On the unit below it is the first one in slot 0 and the second one in slot 1,
so a kernel must take the name from the argument.

| Name | Offset | Size | Content |
|---|---|---|---|
| `boot` | 0 | 256 KB | U-Boot |
| `env` | 256 KB | 8 KB | U-Boot environment, first copy |
| `env2` | 264 KB | 8 KB | second copy |
| `config` | 272 KB | 240 KB | jffs2, shared by both slots, holds the identity of the unit |
| `k0`, `r0` | 512 KB, 1840 KB | 1328 KB, 2512 KB | slot 0: kernel, rootfs |
| `k1`, `r1` | 4352 KB, 5680 KB | 1328 KB, 2512 KB | slot 1: kernel, rootfs |

Then four placeholders of 4 KB, and `linux` and `rootfs`, which are other names of the
running slot. Find a partition by its name in `/proc/mtd`, never by its number.

Read on a unit of the user on 2026-12-25 over the serial console, status `observed`: stock
version 230303 with changes of the user, Linux 2.6.30.9. The label of the board is not
confirmed.

| Item | Value |
|---|---|
| `/proc/mtd` | all 14 names in this order, sizes as in the table, erase size 4 KB. The placeholders are `Partition_008` to `Partition_011` |
| Flash | ID C22017, 8 MB. U-Boot reports MXIC |
| RAM, clocks | 32 MB DDR2, CPU 300 MHz, bus 200 MHz |
| U-Boot | 2011.12, 14 July 2020, 5 s to stop it with a key |
| Start of slot 1 | `bootm` at 0x94440000, `root=31:7` |
| Trial | `boot_by_tryactive` sets `sw_tryactive` to 2, saves, writes 0xe7c00000 to 0xb8003268, then boots the slot |
| Commit | `boot_by_commit` boots the slot of `sw_commit` and does not start the watchdog |
| Shell | busybox 1.12.4 with all commands that `fwu.sh` needs. No `dd`, `head`, `free`, `wget`. `tftp` and `nc` are there |

Trial of 2026-12-25 on this unit, status `verified`: `fwu.sh` of this repository wrote slot
0 from the stock firmware. `sw_tryactive=0` started slot 0 one time. The kernel did not come up
to its services, and the watchdog reset the unit 44 s after "Starting kernel". The next start
was slot 1, without any action.

Second trial, the same day, with byte access to the UART: the kernel starts, finds the flash
ID C22017 and all 14 partitions, mounts the rootfs of slot 0 and the settings partition, and
init starts the services 2 s after the kernel. With that the driver facts on this page and
those for interrupts, timers and UART in `soc.md` work on this unit. Erase and write by the
own driver were used by the settings partition only.

## Controller

SPI controller at 0x18001200 (physical), read window at 0x14000000, 32 MB. U-Boot sets the
timing register at offset 0x0, which must stay as it is.

| Offset | Register |
|---|---|
| 0x4 | read window: bits 31:24 opcode, bits 23:21 size (128 KB shifted by the value), bits 19:18, 17:16 and 12:11 number of wires, bits 15:13 wait, bit 9 addresses of 4 bytes |
| 0x8 | command: bits 31 and 30 chip select, active low, bits 29:28 bytes for each access minus one, bit 27 ready, bits 26:25 number of wires, bits 11 and 10 chip select is off (status), bit 4 idle |
| 0xc | data, the first byte in bits 31:24 |

- A command: wait for ready and idle, select off, select on, opcode, address, data, select off.
- A read through the window can leave a chip select on. Pulse both before a command.
- Values on the stock firmware: 0x4 = 0x03c00000, 0x8 = 0xc8000c10 at idle.
- The chip of ODI OSS is a Macronix with the ID 0xc22017, 8 MB. Standard opcodes: 0x03 read,
  0x02 write a page of 256 bytes, 0x20 erase 4 KB, 0x06 write enable, 0x05 status, 0x9f ID.

## Slots

| Environment name | Meaning |
|---|---|
| `sw_active` | slot of the last boot |
| `sw_commit` | slot that boots after a power cycle or a failed trial |
| `sw_tryactive` | slot to boot one time with the watchdog on. U-Boot sets it back before it starts the kernel |

- U-Boot checks the header and data checksum of the uImage. A kernel that is erased or
  short does not start. So the order of a flash is: erase both, write the rootfs, write
  the kernel last.
- A write to the environment erases a whole copy. Do not write it without need.
- Each copy: CRC32 in big-endian over all bytes from offset 5, at offset 4 a mark, then `key=value` texts with a zero after
  each, and one more zero at the end. The copy with the higher mark is used, `env` when both have the same. `odi`,
  `docs/kb/rtl9601-uboot-env.md`.
- `src/nijika/flash.c` writes the copy that is not in use with mark 1, reads it back, then writes 0 to the mark of the
  other one, which needs no erase. So one good copy is there at each moment.
- `nijika_devopt` is a key of this firmware: the agreement to the Developer Options (`docs/build.md`, "Variants"). Written one time.
- `sw_tryactive`: 2 is none. Any value but 0 and 2 starts slot 1.
- `verified` on the M110, 2026-12-27, `log/flashrun-3282a52-20261227.txt`: format of both copies, 76 keys, `env2` in use. After
  a write by `flash.c` U-Boot loaded `env`, started slot 0 one time and set `sw_tryactive` back to 2. Erase of a slot by the own
  driver 25 s, write and compare 8 s.

## .image

A tar archive with five members, in the order that the stock upload expects:

| Member | Content |
|---|---|
| `fwu.sh` | flasher. The unit runs it as `fwu.sh <slot> <archive>` in the directory where the archive is unpacked |
| `fwu_ver` | version, one line |
| `md5.txt` | `md5sum` output for the four other members |
| `rootfs` | squashfs |
| `uImage` | kernel |

- The tar of the stock firmware is busybox 1.12.4. It reads GNU tar headers. It refuses
  ustar headers as bsdtar writes them.
- The stock shell has no `command -v`. The stock image has no `cut` (one of two images),
  `dd`, `head`, `tail`, `tr`, `wc`, `sort`, `basename` or `find`. It has `sed`, `cksum`, `cmp`,
  `md5sum`, `tar`, `grep`, `cat`, `expr`, `flash_eraseall`.
- `/tmp` of the unit is RAM. The archive must not be unpacked as a whole: each member goes
  from the archive to the flash.

## Rootfs

squashfs 4.0. The stock kernel reads LZMA with 1 MB blocks. Linux 6.18 has no LZMA for
squashfs, so this firmware uses XZ. A big block costs RAM in the kernel: ODI OSS uses
256 KB.
