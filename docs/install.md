# Install

For the M110 (SFP). **Never on a Z110.** The unit has two slots. This writes the slot that does not run, and the stock firmware
stays in the other one. What was done here: from a modified stock firmware 230303 over the serial console and the network. An unmodified
one and the upload page of the stock firmware were not tried.

At your own risk: a stick that does not start any more needs the serial console, and the pins are inside the case.

## Before

1. A full copy of the flash, and note the serial number, the PLOAM password and the VLAN of your line.
2. Login on the stock firmware, telnet or serial. Which slot runs, and which one is the default:

```
cat /proc/cmdline
nv getenv sw_commit
```

`root=31:5` is slot 0, `root=31:7` is slot 1. Both answers must be the same slot. The other one is the target, `0` or `1`.

## Write

The image goes to the RAM. On the stick:

```
mkdir -p /var/tmp/nj; cd /var/tmp/nj; nc -l -p 12345 > i
```

On the PC, with the address of the stick:

```
nc -q 1 192.168.1.1 12345 < nijika-luna-oem-<date>-<commit>-m110.image
```

On the stick, with the target slot in place of `0`. The checksum must be the one of `md5sum` on the PC:

```
md5sum i
tar xf i fwu.sh md5.txt
sh ./fwu.sh 0 i
```

It checks the board, the slot, the size and the checksums before it erases anything. The end must be
`slot 0 is written and checked. It is not active.` After an error do not start that slot.

## Trial boot

```
nv setenv sw_tryactive 0
reboot
```

The slot starts **one time**. When it does not come up, the watchdog restarts the unit into the stock firmware. A reboot or a power
cycle does the same.

- Address: 192.168.1.1. WinBox and LLDP show it. Web UI, user `root`, password `admin`. **Set another one first**, System > Password / Reboot.
- The release image is for a Nijika V2.0 only: `nv getenv nijika_hw` on the stock firmware must say `V2.0`. SSH takes the key of the maintainer only.
  `docs/build.md`, "Variants".
- The device reports itself as a Huawei HG8240H5. The serial number and the PLOAM password come from the settings of the stock firmware.
- Status > VLAN Status shows what the OLT set up. No Internet: GPON > PON Logger tells which step fails, and has a report for a bug report.

## Keep it, or go back

System > Flash Layout. "Commit" makes the running slot the default. After that a failed start does not go back by itself. "Switch" starts
the other slot one time. A later update in System > Firmware Update writes the slot that does not run: after a commit that is the one with
the stock firmware.
