# Flash, boot slots and the .image file

Status words: see CLAUDE.md, section 3. All facts here have the status `odi`. Source: ODI
OSS, commit `6aa82124`: `docs/FLASHING.md`, `image/`, `kernel/618/config`. The sizes of the
kernel and rootfs partitions are the same in the M110 budget of CLAUDE.md. The rest of the
table is not checked on an M110.

## Partitions

8 MB SPI NOR, device name `rtk_spi_nor_mtd` in the `mtdparts=` argument of U-Boot.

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
