# Web API of webd

`webd` and `nijika` are one program (`src/nijika`). `nijika json <object>` gives the same JSON.

## Access

- Listens on `LAN_IP`:80 (default 192.168.1.1), with the Half-Bridge enabled also on 198.51.100.1:80. Bound to `eth0`: a connection
  from the PON or from `ppp0` gets no answer. `WEB=off` in the settings disables it.
- Also on the IPv6 link-local address of `eth0`, port 80, see "Access by the MAC address". SSH and Telnet have no IPv6.
- `Host` must be one of these addresses. IPv6 as `[address]`, in any form. A zone (`%25eth0`) is ignored.
  `127.0.0.1` and `localhost` with any port are accepted too, for an SSH tunnel: `ssh -L 8000:192.168.1.1:80 root@192.168.1.1`, then `http://127.0.0.1:8000`.
- POST needs `Origin` with the same host and the header `X-Nijika`. Body: `application/x-www-form-urlencoded`,
  at most 8 KB with the head.
- Session: cookie `nijika`, `HttpOnly`, `SameSite=Strict`, 30 minutes without a request, 4 at most.
- Password: that of root in `/etc/shadow`. After 3 wrong ones a pause of 2 s, doubled each time, 60 s at most.

## Access by the MAC address

For a program that has to reach a unit with an unknown or wrong IP address. The PC needs no address in the subnet of the unit.

1. Send an MNDP request: 4 zero bytes by UDP to 255.255.255.255, port 5678. Each unit with `NEIGHBOR=on` (default) answers with its MAC address (field 1),
   name and addresses, and announces itself every 30 s.
2. Make the link-local address of the MAC address (RFC 4291, appendix A): invert bit 1 of the first byte, put `ff:fe` in the
   middle, `fe80::` before it. `02:11:22:33:44:55` gives `fe80::11:22ff:fe33:4455`.
3. Connect to port 80 of it with the index of the network interface as the scope. Same requests, same password.

- PC and unit must be in the same Layer 2 network. A router between them does not pass it, also not one that has the unit in its SFP port.
- HTTP without encryption, as on IPv4.
- A web browser takes no address with a zone, so this is for programs.
- The unit takes no address, route or DNS server from a router advertisement.
- Test: `test/link_local.py`, with the image in qemu. Not tested on a unit yet.

## Requests

| Request | Session | Content |
|---|---|---|
| GET `/api/session` | no | `signed_in`, `hostname`, `version`, `no_password` and `default_password` (null without a session), `oem` (the variant of the image), `developer` (Developer Options enabled, false without a session), `confirm_seconds` |
| POST `/api/login` | no | `username` (only `root`), `password` |
| POST `/api/logout` | yes | |
| GET `/api/status` | yes | see below |
| GET `/api/halfbridge` | yes | `half_bridge` as in the status, `subnet`, `addresses`, `lease_time`, `reconfigure`, `part`, `leases`, `prefixes` |
| GET `/api/vlans` | yes | VLANs (`unis`: the kinds of UNI, `PPTP` or `VEIP`, after the type of the bridge port, not after class 171), their GEM ports, `private_me` (ONT vendor and the private classes that an upload has now, null when not known), `lan` (the LAN port that is the host port), rules of the switch, result of the discovery |
| GET `/api/route` | yes | `routes`: the routing table of the device, `[network, length, gateway, interface]` |
| GET `/api/hood` | yes | for "Under the Hood": `pon`, `counters`, `host`, `nic` (the `/proc` files of the drivers, no serial number), `bridge` (queues `[queue, T-CONT, weight]`, up `[flow, GEM, queue]`, down `[row, GEM, type]`), `irqs`, `module` (SFF-8472, limits as high and low alarm, high and low warning), `omci` (requests by type and class, `answer`: `known`, `fake`, `refused`) |
| GET `/api/mib` | yes | OMCI entities as `[class, id, [attributes], [[attribute, row], ...], set]`, values in hex. `set`: the attributes that the OLT wrote with a Set, bit 15 is attribute 1 |
| GET `/api/settings` | yes | table of the settings, ONT presets |
| POST `/api/settings` | yes | `KEY=value`, more than one. All are saved or none. Empty value: default |
| POST `/api/confirm`, `/api/revert` | yes | ends the trial |
| POST `/api/scan` | yes | starts the PPPoE discovery. 409 while one runs |
| POST `/api/password` | yes | `old`, `new` |
| GET `/api/log` | yes | kernel log, text |
| GET `/api/olt-image` | yes | the image that the OLT sent, as a file. 404 without a copy |
| GET `/api/olt-image/state` | yes | `state` (`receiving`, `complete`, `invalid`, `incomplete`), `stored`, `reason` (no copy: `memory`, `write`, `invalid`, `incomplete`), `kind` (`voip`: a VoIP profile, `xml`, `text`, `other`), `size`, `crc`, `age` (s). null: the OLT sent none since the start |
| POST `/api/olt-image/delete` | yes | 409 while the OLT sends |
| GET `/api/developer` | yes | `available` (false in `dev`), `enabled`, `agreed`: null or `date` (null: the clock was not set) and `version` of the firmware |
| POST `/api/developer` | yes | `enabled` `on` or `off`. The first time `on` needs `agree=yes`: it is recorded in the U-Boot environment first, and only then enabled. 409 without it |
| POST `/api/reboot` | yes | |

An error is `{"error": "..."}` with 400, 401, 403, 404, 405, 409, 413, 429 or 500.

## Status

Each value is read. What is not there is `null`.

| Object | Values |
|---|---|
| `device` | `hostname`, `version`, `board`, `kernel`, `load`, `cpu`, `cpu_total`, `cpu_idle`, `slot`, `uptime` (s), `ont`, `memory_total`, `memory_free` (kB) |
| `ont` | `ip`, `mask`, `mac`, `serial` |
| `ports` | bytes since the start: `pon_rx_bytes`, `pon_tx_bytes`, `host_rx_bytes`, `host_tx_bytes`. `chip_mc` |
| `pon` | `state`, `state_seconds`, `onu_id`, `rx_dbm`, `tx_dbm`, `temperature_mc`, `bias_ua`, `supply_uv`, `bip_bits`, `fec_lost_words`, `alloc_ids`, `ds_frames`, `ds_gem_idle`, `ds_fec` |
| `host` | `mode`, `set`, `state`, `sync`, `signal`, `link`, `pause`, `eeprom`, `changed` (s), `reason` |
| `omci` | `received`, `sent` |
| `half_bridge` | `on`, `up`, `address`, `gateway`, `mtu` (up), `mtu6` (the same or less), `mru` (down, null: not known), `seconds`, `dns`, `address6` (of the unit itself, in the /64 that the ISP announces, else null), `prefix`, `dns6`, `router`, `hardware`, `hardware6`, `cpu_reason` (`router`: no router yet, `refused` by the switch, `disabled`, `subnet`, else null) |

Utilization of the shared PON, all ONUs: between two answers, `38880 - 5 x idle / frames` bytes of each frame of 125 us
are for some ONU. With `ds_fec` 2448 bytes less are there.

## Settings

The table is in `src/nijika/settings.c`: key, kind, range, cost, help. A key that is not in it is refused. `cost` is
`none`, `service`, `internet` or `reboot`. An `oem` image leaves out the settings that its pages do not have, and refuses them with 400. The PPPoE and the PLOAM password go in and never out.

A MAC address is kept as `02:00:5e:00:53:01`, also when it comes with `-` or without separators, a mask as
`255.255.255.0`, also when it comes as `24`.

`HALF_BRIDGE`, `HOST_MODE`, `LAN_IP` and `LAN_MASK` start a trial: without `/api/confirm` in 120 s, or after a restart, the settings before
it come back. The CLI has no trial.

## PON Logger

| Request | Content |
|---|---|
| GET `/api/capture` | `phase`, `attempt`, `light`, `o5`, `dark` (ms since the start, null: none), `lost`, `highest`, `baseline`, `recording`, `ready_in` (ms, null: complete), `now` |
| GET `/api/ponlog/<n>` | text, the events after number n, 0 for all: `<number> <seconds>.<ms> <kind> <text>` |
| GET `/api/report` | text, everything for troubleshooting, personal data masked |

- `phase`: `baseline`, `wait_fibre`, `ranging`, `o5_settling`, `ready` (20 min after light with O5), `no_o5` (5 min after light without
  O5). Light after 5 min without it starts a new attempt. These are the times of the PON Logger of Peter-PON.
- `recording`: false when the capture is complete, or 1 h after light without O5. A loss of light or O5 starts it again, until 20 min after O5
  is back. While it is stopped, changes of light, ONU state and LAN link are still written, and the system log has the rest.
- The service `nijika logger` writes the events, 288 KB of RAM at most. It only reads. Events of the start stay, the others are the
  newest. They are lost at a reboot.
- Masked in the report: serial number, PLOAM password, LOID, PPPoE account, last half of MAC addresses, public IPv4 and all IPv6
  addresses. The page shows the serial number in the PLOAM messages, for the user who is signed in.

## Flash

| Request | Content |
|---|---|
| GET `/api/flash` | `running`, `committed`, `next` (slot, -1: none), `refused` (why no image can be written now), `auto_commit`, `slots`, `partitions`, `job` |
| POST `/api/firmware` | the bytes of an `.image`, not a form, 4 MB at most. Then the check starts by itself |
| POST `/api/flash/write` | writes the checked image to the slot that does not run |
| POST `/api/flash/switch` | the other slot at the next start, one time, and a reboot |
| POST `/api/flash/commit` | the running slot at each start |

- `slots`: `slot`, `valid` (header of the kernel), `version` (null: other firmware), `kernel`, `date`, `kernel_size`, `rootfs_size`,
  `kernel_room`, `rootfs_room`.
- `auto_commit`: true in the variant `oem`, which commits its slot by itself after 60 s of operation. `docs/build.md`, "Variants".
- `job`: `lines` of `fwu.sh`, `state`: `none`, `running`, `checked`, `refused`, `written`, `failed`.
- All of it needs the session. 409 when it is not possible: another write, a running slot that is not committed, no checked image.
- The flasher is the one of this system. The `fwu.sh` in the file is not executed.
- `switch` checks the checksum of the kernel first, as U-Boot does. No power cut leaves both copies of the U-Boot environment bad.

## Time, routes, Telnet

- `status` has `time`: `now` (null before the first answer), `zone`, `ntp`, `server`, `stratum`, `offset_ms`, `age` (s).
- `nijika ntp` asks the servers of `NTP_SERVER`, then with the Half-Bridge on the router itself, at its WAN address. The way is `LAN_GATEWAY`. The unit has
  no NAT and no address of its own in the Internet, so in both modes a router has to pass its packets on.
- The clock starts in 1970. Before the first step the client moves the times in the files of the Half-Bridge, so no lease and no prefix looks as ended.
  Checked on an M110 with r122 on the line of Unifi: a step of 56 years, 90 of 90 pings on IPv4 and on IPv6 meanwhile.
- `LAN_GATEWAY`, `LAN_ROUTES`, `LAN_DNS` are for the unit itself. A change is a trial, as the management address.
- Telnet is off. `TELNET=on`: on the management address only, not on 198.51.100.1. In the variant `oem` with the Developer Options only.

## PPPoE discovery

`/etc/init.d/pppoescan` runs it once, when the VLANs of the OLT are the same for 5 s, and again when an OLT gives other ones. With the
Half-Bridge on it waits for the session, one minute at most. For each VLAN: the kernel gives
it to the CPU, 3 PADI at most with 1 s each, no login. An active session stays up, also in the
switch: the VLAN of the search is opened beside it, for discovery frames only. Result: `/var/run/nijika/scan`.

`scan_vlans` has the VLANs to try: those of the OLT. An OLT can let all VLANs pass and name none (`all_pass`): then
`PPPOE_VLAN`, 500, 400 and 209.

`/api/mib` has no serial number, password or account: `src/nijika/mib.c` has the list of classes.
