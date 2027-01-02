# Build

```
./build.sh
```

It needs an x86-64 PC with Docker, `git` and `curl`, and about 3 GB of disk. No root, but
the user must be allowed to use Docker. Test level 3 also needs `bwrap` and the binfmt
entry `qemu-mips` with flag F (Debian and Ubuntu: `qemu-user-static` or `qemu-user-binfmt`).
Without them it prints `SKIP`, and the level fails.

| Step | Result |
|---|---|
| `toolchain` | nijika-toolchain, unpacked in `build/nijika` |
| `kernel`, `busybox`, `dropbear` | `build/uImage`, `build/vmlinux`, `build/*.elf`. `packages` runs the three at the same time |
| `rootfs` | `build/rootfs`, `build/rootfs.img` |
| `image` | size check, test level 2, then `out/*.image` with `SHA256SUMS` and `size.txt` |
| `test` | the test levels 1 to 4 at the same time. `test1` to `test4` run one |

- A finished package step runs again when its inputs or its code changed. To start from
  zero, delete `build/`.
- The sources are fetched on the PC. The build runs in `tools/root/Dockerfile`, a Debian
  image by digest with packages of one date, without a network.
- The toolchain comes from its release. An own archive goes in `dl/`, or its path in `NIJIKA_TOOLCHAIN`. The hash in
  `sources.conf` is checked in each case.
- pppoe-half-bridge is taken from its commit in `sources.conf`. `NIJIKA_HALFBRIDGE` is the path of a clone instead.
- The name and all dates in the image come from the last commit. A tree with changes gives
  a name with `-dirty`.
- `ROOT_PW` sets the root password of the image, which has only its SHA-512 crypt hash.
- With the same commit, variant, key and password, the image has the same bytes.

## Variants

`./build.sh [oem|dev] [step...]`. `build/` has the variant that was built last, and the tests are for that one.

| | `oem`, the default | `dev` |
|---|---|---|
| Use | release | lab |
| Board | Nijika V2.0: `nijika_hw` in the U-Boot environment | any M110 |
| Root password | `admin` | none |
| SSH | the key `image/oem.pub` only, or that of `OEM_KEY`. Without a key: no SSH | password, or none with an empty one, and keys of the user |
| Telnet | setting, with the Developer Options only | setting |
| Commit after an update | by itself, after 60 s of operation | by the user |
| Pages | without ONT Identity and Flash Layout. Advanced: LAN Discovery only. All but the laser setting with the Developer Options | all |
| `BOSA_LASER_UNVERIFIED` | no effect | setting |
| Needs | nothing | the private repository nijika-luna-dev, beside this one or at `NIJIKA_DEV` |

- The board check is in `fwu.sh`, before anything is erased, and at each start (`/usr/libexec/nijika/hwcheck`). On another board the PON stays
  off, the console says why, and the other slot starts. Nothing is committed. An environment that cannot be read is no other board.
- `oem` commits its slot by itself (`/etc/init.d/commit`), also after the first installation. The first start is still one trial boot of U-Boot. The slot
  is committed after 60 s in a row with the watchdog service, the same web server process on port 80 (not with `WEB=off`) and no kernel fault. The PON does not
  count. A start that hangs, or a power cycle before that, goes back to the slot before. A system in the RAM and a boot test commit nothing.
- The web server refuses the settings that the pages of `oem` do not have. `nijika set` on the command line has all of them.
- **Developer Options** (`oem`, System > Developer Options): the pages ONT Identity and Flash Layout, and the OMCI, GPON, P-bit and Telnet settings of Advanced. The
  user has to take the responsibility first. That is recorded one time as `nijika_devopt=<date>,<version>` in the U-Boot environment, which neither the
  settings nor an update touch. Read it with `nv getenv nijika_devopt`. The switch itself is `DEVELOPER_OPTIONS` in the settings and has no effect
  without the record. To disable it hides the pages and stops Telnet; other changed settings stay in effect. `BOSA_LASER_UNVERIFIED`, SSH with the key only, the
  board check and the automatic commit are the same with it.
- The variant is no protection against another image: an image has no signature, so Firmware Update takes a `dev` image as well, and the
  boot loader starts any valid one.

## Image

| File name | Meaning |
|---|---|
| `nijika-luna-<variant>-<date>-<commit>-m110.image` | `oem` or `dev`. Its version inside is `nijika-r<revision>-<date>-<commit>`, the revision is the number of commits |

The names of stage 1 end with `-stub`. Their kernel cannot start, and `fwu.sh` refuses them.

## Target flags

`flags.mk` of the toolchain, plus `-fno-schedule-insns2` until the probe of the toolchain
for a load after a multiply or divide ran on a unit. The compiled libc and libgcc of the
toolchain do not have this flag.

## Instruction gate

The programs must pass `isa-allowlist`. The kernel must pass `isa-audit`, and what
`isa-allowlist` reports for it must be in `test/isa-kernel.txt`, with encoding and function.
That table has three kinds of lines: `sll` and `rfe`, which `objdump` prints under other names,
the Lexra SLEEP instruction, which ODI OSS ran on a unit, and instructions in handlers for exceptions that this CPU does not have. No program may
use the table.

## Tests

| Level | File | What it needs |
|---|---|---|
| 1 | `test/host.sh`, `test/fwu.sh`, `test/fs_options.sh`, `test/drivers.sh` with `test/model/` | build root |
| 2 | `test/isa.sh`, `test/isa_self.sh` | build root |
| 3 | `test/user.sh`, and `test/fwu.sh` with the MIPS busybox | the PC, see above |
| 4 | `test/system.sh` | build root |

## Boot test on a unit

`tools/boot-test.py --log log/boots.txt --count 20` starts a slot from the U-Boot prompt with
the argument `nijika.boottest=<seconds>`. The system then reports its state in the kernel log,
runs for that time and reboots. With `--count 1 --time 300` it compares the clock of the unit
with that of the PC. It needs the serial port for itself and one reset of the unit at the
start. It does not write to the U-Boot environment, so the committed slot stays as it is and
starts after the last boot. The watchdog runs in each boot.

Without the argument, the program ends at once. Who can give the argument has the U-Boot
prompt, and with it the whole unit.

`tools/host-soak.sh <log directory> 24 8` watches the host port of a running unit over SSH for 24 hours
in mode 8: ping, write counter, uptime, with restarts of services and traffic pauses.

## Not covered by the tests

- The kernel of the unit is built, checked and unpacked, but the tests never start it.
- The cache code, the board setup and the watchdog driver have no model.
- The settings partition: qemu has no such flash, so level 4 tests the case without it.
- The time stamps of the kernel log: the test kernel has them off. Level 1 checks that the
  option is on in the unit kernel.
- `fwu.sh` with the shell and commands of the stock firmware.

## Sources

Each hash in `sources.conf` is written only after the archive passed `gpg --verify` with
the signature of its project. Checked on 2026-12-25, all good:

| Archive | Signer | Primary key |
|---|---|---|
| `linux-6.18.71.tar.xz` (over the unpacked `.tar`) | Greg Kroah-Hartman | `647F28654894E3BD457199BE38DBBDC86092693E` |
| `busybox-1.38.0.tar.bz2` | Denis Vlasenko | `C9E9416F76E610DBD09D040F47B70C55ACC9965B` |
| `dropbear-2026.95.tar.bz2` | Dropbear SSH Release Signing | `F7347EF2EE2E07A267628CA944931494F29C6773` |

The hash of the kernel is also in `sha256sums.asc` of kernel.org. The dropbear key comes
from the server of the project and is the same on `keyserver.ubuntu.com`.

For a new version: get archive and signature, compare the primary key with the table,
verify, write the hash, update this page.
