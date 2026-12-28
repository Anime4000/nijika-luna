#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""PON Logger and report: test/logger.py <nijika command...>

With NIJIKA_TEST=--test-build also the parts that need the test hooks of -DNIJIKA_TEST."""
import os
import re
import shutil
import subprocess
import sys
import tempfile

NIJIKA = sys.argv[1:]
here = os.path.dirname(os.path.abspath(__file__))
HOOKS = '--test-build' in os.environ.get('NIJIKA_TEST', '')
tmp = tempfile.TemporaryDirectory()
R = tmp.name + '/r'
passed = failed = 0


def check(name, ok, more=''):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print('FAIL ', name, str(more)[:700])


def cli(*args, text=''):
    p = subprocess.run(NIJIKA + ['-R', R, *args], input=text, capture_output=True, text=True, timeout=60, check=False)
    if p.returncode:
        check(f'{args}: status', False, p.stderr)
    return p.stdout


def events():
    return [re.fullmatch(r'(\d+) (\d+\.\d{3}) (\S+) ([ -~]*)', x).groups() for x in cli('log').splitlines()]


shutil.copytree(here + '/fixtures/web', R)
os.makedirs(R + '/etc/config/nijika')
SECRET = {'PPPOE_USER': 'someone@isp.example', 'PPPOE_PASSWORD': 'not-a-real-one', 'LOID': 'LOID-0042', 'LOID_PASSWD': 'loid-pw', 'GPON_PLOAM_PASSWD': 'ploam-pass'}
with open(R + '/etc/config/nijika/settings', 'w', encoding='ascii') as f:
    f.write('HALF_BRIDGE=on\nPPPOE_VLAN=500\n' + ''.join(f'{k}={v}\n' for k, v in SECRET.items()))
with open(R + '/var/log/messages', 'a', encoding='latin1') as f:
    f.write('Jan  1 00:00:09 nijika-luna daemon.info omcid: bad \x1b[31m\xff text\n')
with open(R + '/proc/nijika_pon_ploam', encoding='ascii') as f:
    line = f.read().splitlines()[-1].split()
base = int(line[-1])
with open(R + '/proc/nijika_pon_ploam', 'a', encoding='ascii') as f:
    for i, count in enumerate(('00 00 00 00', '00 00 01 02'), 1):
        f.write(f'5.0{i}0 sent id 7 type 0x08 {count} 0{i} 00 00 00 00 00 count 1 last 5.0{i}0 number {base + i}\n')
cli('logger', 'once')
e = events()
check('REI only with errors', [x[3] for x in e if ' REI ' in x[3]] == ['Tx REI ONU-ID 7: 00 00 01 02 02 00 00 00 00 00'], e)
text = [x[3] for x in e if x[2] == 'ploam' and ' REI ' not in x[3]]
check('PLOAM by name', text[0] == 'Rx Upstream_Overhead ONU-ID 255: 20 00 00 aa ab 59 83 20 00 00' and text[1].startswith('Tx Serial_Number_ONU') and
      text[3].startswith('Rx Ranging_Time ONU-ID 7') and text[5] == 'Tx Password ONU-ID 7: ' + ' '.join(['xx'] * 10) and len(text) == 6, text)
check('light', any(x[2] == 'optics' and x[3].startswith('Rx -18.51 dBm') for x in e), e)
check('numbers without a gap', [int(x[0]) for x in e] == list(range(1, len(e) + 1)))
if HOOKS:
    check('state of the kernel, with its own time', ('3.264', 'pon', 'O4 to O5, ranging_time, ONU-ID 7') in [x[1:] for x in e] and not any('switch' in x[3] for x in e), e)
    check('other parts of the kernel', {('8.443', 'bridge'), ('11.202', 'lan')} <= {x[1:3] for x in e})
    check('services', any(x[2:] == ('omci', 'create 171/0x0008 Extended VLAN mask 0x0000 result 0') for x in e) and
          any(x[2:] == ('pppoe', 'pppoe: session up on ppp0, MTU 1500') for x in e) and not any('dropbear' in x[3] or 'Child' in x[3] for x in e), e)
    check('bytes that no terminal should see', any(x[3] == 'bad _[31m_ text' for x in e), e)
n = len(e)
cli('logger', 'once')
e = events()
check('a restart goes on and repeats no PLOAM', e[n][3] == 'restarted' and len([x for x in e if x[2] == 'ploam']) == 7 and int(e[-1][0]) == len(e), e[n:])

# O5 for longer than the capture takes: nothing is recorded, until O5 is lost. This run has the clock of the PC
with open('/proc/uptime', encoding='ascii') as f:
    up = int(float(f.read().split()[0]) * 1000)
with open(R + '/proc/nijika_pon', encoding='ascii') as f:
    pon = f.read()
state = R + '/var/run/nijika/ponlog.state'
with open(state, encoding='ascii') as f:
    kept = f.read()
OLD = f'attempt 1\nlight {up - 1300000}\no5 {up - 1290000}\ndark -1\nlost 0\nsince {up - 1300000}\nhighest 5\nin_o5 1\nbaseline 0\n'
for name, now, want in (('stopped', pon, False), ('again with the loss of O5', re.sub(r'(?m)^state .*', 'state O2', pon), True)):
    with open(state, 'w', encoding='ascii') as f:
        f.write(OLD)
    with open(R + '/proc/nijika_pon', 'w', encoding='ascii') as f:
        f.write(now)
    n = int(events()[-1][0])
    # Without the log of the kernel: a change of the state there starts the recording too
    os.rename(R + '/var/log/kmsg', R + '/var/log/kmsg.off')
    cli('logger', 'once')
    os.rename(R + '/var/log/kmsg.off', R + '/var/log/kmsg')
    e = events()[n:]
    check('recording ' + name, any(x[2] == 'optics' for x in e) == want, e)
with open(R + '/proc/nijika_pon', 'w', encoding='ascii') as f:
    f.write(pon)
with open(state, 'w', encoding='ascii') as f:
    f.write(kept)

r = cli('report')
for k, v in {**SECRET, 'serial': 'TEST12345678', 'serial bytes': '12 34 56 78', 'serial half': '12345678'}.items():
    check(f'report without {k}', v.lower() not in r.lower())
check('report: its parts', all('======== ' + x in r for x in ('Capture', '/proc/nijika_pon', 'PON Logger', 'VLANs', 'Settings', 'Kernel log', 'System log')) and
      'PPPOE_VLAN=500' in r and 'PPPOE_PASSWORD=(set)' in r and 'Ranging_Time' in r)
if HOOKS:
    check('report: no public address', '203.0.113.9' not in r and 'x.x.x.x' in r)
    for a, b in (('02:00:5e:29:96:b2', '02:00:5e:xx:xx:xx'), ('to 02:00:5E:D5:2A:3C via', 'to 02:00:5E:xx:xx:xx via'), ('ip 8.8.4.4, x', 'ip x.x.x.x, x'),
                 ('100.64.0.2 10.1.2.3 192.168.1.1/24 172.20.0.1', None), ('198.51.100.1', None), ('172.33.0.1', 'x.x.x.x'), ('2001:db8:1200::/56', '<ipv6>/56'),
                 ('fe80::200:5eff:fe29:96b2', '<ipv6>'), ('2001:db8:1:2:3:4:5:6 a', '<ipv6> a'), ('Jan  1 00:00:04 x', None), ('23:03:39', None), ('V5R019C00S105 1.2.3', None),
                 ('0x21808 00000000 800fa008', None), ('Secret99 secret99x', '<masked> <masked>x'), ('6.18.71 v1.38.0.', None), ('', None)):
        check(f'mask {a}', cli('mask', 'SECRET99', text=a) == (a if b is None else b), cli('mask', 'SECRET99', text=a))
    cli('fill', '9000')
    size = {x: os.path.getsize(f'{R}/var/run/nijika/ponlog.{x}') for x in ('first', 'old', 'new')}
    e = events()
    check('at most 288 KB, the start stays, the end is there', max(size.values()) <= 96 * 1024 and e[0][3] == 'started' and e[-1][3].endswith(', 0') and
          [int(x[0]) for x in e] == sorted(int(x[0]) for x in e), size)

    # seconds, light, state of the ONU, and after it the phase, attempt, losses of O5 and if it records
    STEPS = [(1, 0, 1, 'baseline 0 0 on'), (300, 0, 1, 'baseline 0 0 on'), (301, 0, 1, 'wait_fibre 0 0 on'), (302, 1, 2, 'ranging 1 0 on'), (310, 1, 5, 'o5_settling 1 0 on'),
             (400, 0, 1, 'o5_settling 1 1 on'), (410, 1, 5, 'o5_settling 1 1 on'), (1501, 1, 5, 'o5_settling 1 1 on'), (1502, 1, 5, 'ready 1 1 on'), (1609, 1, 5, 'ready 1 1 on'),
             (1610, 1, 5, 'ready 1 1 off'), (1700, 0, 1, 'ready 1 2 on'), (1899, 1, 5, 'ready 1 2 on'), (2000, 0, 1, 'ready 1 3 on'), (2300, 1, 2, 'ranging 2 0 on'),
             (2599, 1, 3, 'ranging 2 0 on'), (2600, 1, 3, 'no_o5 2 0 on'), (2700, 1, 5, 'o5_settling 2 0 on'), (3500, 1, 5, 'ready 2 0 on'), (3899, 1, 5, 'ready 2 0 on'),
             (3900, 1, 5, 'ready 2 0 off'), (4000, 1, 1, 'ready 2 1 on'), (7599, 1, 3, 'ready 2 1 on'), (7600, 1, 3, 'ready 2 1 off'), (9000, 1, 5, 'ready 2 1 on')]
    out = cli('capture', text=''.join(f'{a} {b} {c}\n' for a, b, c, _ in STEPS)).splitlines()
    check('capture: 5 min dark, 20 min with O5, 5 min without', out == [x[3] for x in STEPS], [(a, b) for a, b in zip(out, STEPS) if a != b[3]])
    out = cli('capture', text='1 1 5\n1200 1 5\n1201 1 5\n').splitlines()
    check('capture: light from the start', out == ['o5_settling 1 0 on', 'o5_settling 1 0 on', 'ready 1 0 off'], out)
print(f'logger: {passed} passed, {failed} failed')
sys.exit(failed > 0)
