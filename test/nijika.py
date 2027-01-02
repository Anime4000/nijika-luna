#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""nijika and webd on recorded data: test/nijika.py <omcid command> -- <nijika command...>

For the build of this PC with the sanitizers and -DNIJIKA_TEST, and for the MIPS one in qemu.
"""
import atexit
import json
import os
import random
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.parse
import xml.dom.minidom

here = os.path.dirname(os.path.abspath(__file__))
at = sys.argv.index('--')
OMCID, NIJIKA = sys.argv[1:at], sys.argv[at + 1:]
tmp = tempfile.TemporaryDirectory()
R = tmp.name + '/r'
passed = failed = 0


def check(name, ok, more=''):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print('FAIL ', name, str(more)[:400])


def cli(*args, code=0):
    p = subprocess.run(NIJIKA + ['-R', R, *args], capture_output=True, text=True, timeout=30)
    if 'Sanitizer' in p.stderr or 'runtime error' in p.stderr or p.returncode < 0:
        check('no error of the sanitizers ' + ' '.join(args), False, p.stderr)
    return p.stdout if p.returncode == code else None


def settings():
    with open(R + '/etc/config/nijika/settings', encoding='utf-8') as f:
        return f.read()


def unit(session, ont='dpn-fx3060v'):
    shutil.rmtree(R, ignore_errors=True)
    subprocess.run(['sh', here + '/web_root.sh', R, session, *OMCID], check=True, env=os.environ | {'ONT_PRESET': ont})


unit('unifi')
os.mkdir(R + '/www')
TEST = b'the page'
with open(R + '/www/index.html.gz', 'wb') as f:
    f.write(TEST)

# ---- the files of the pages: each one can be read, and each name in them is there
WEB = here + '/../src/web/'
names = os.listdir(WEB)
for n in names:
    with open(WEB + n, encoding='utf-8') as f:
        t = f.read()
    if n.endswith('.svg'):
        try:
            xml.dom.minidom.parseString(t)
            check(f'{n} is XML', True)
        except xml.parsers.expat.ExpatError as e:
            check(f'{n} is XML', False, e)
    used = re.findall(r"""(?:from |import\(|import |src="|href="|src: )['"]?(?:\./)?([a-z0-9]+\.(?:js|css|svg))""", t)
    check(f'{n}: what it names is there', all(u in names for u in used), used)

# ---- the command line
check('VLANs of the Unifi session', cli('vlan') == ' 209  PPTP VEIP\n 400  VEIP\n 500  PPTP VEIP\n', cli('vlan'))
j = json.loads(cli('json', 'vlans'))
way = {(v['vid'], w['uni']): [g['gem'] for g in w['gems'] if not g['down_only']] for v in j['vlans'] for w in v['ways'] if w['gems'] and not w['gems'][0]['down_only']}
check('the GEM port of each VLAN and port', way == {(209, 'PPTP'): [284], (209, 'VEIP'): [285], (400, 'VEIP'): [283], (500, 'PPTP'): [263], (500, 'VEIP'): [264]}, way)
check('the scan of the file', [(r['vid'], r['answer'], r['name']) for r in j['scan']['results']] ==
      [(209, 'none', None), (400, 'none', None), (500, 'server', 'BNG-EXAMPLE-1')] and not j['scan']['running'])
check('discovery: the VLANs of the OLT only', j['scan_vlans'] == [209, 400, 500] and not j['all_pass'], j['scan_vlans'])
mib = cli('json', 'mib')
classes = {e[0] for e in json.loads(mib)['entities']}
check('no identity in the entities', not classes & {256, 257, 131, 134, 148, 157, 340} and {262, 268, 171, 84} <= classes, classes)
s = json.loads(cli('json', 'status'))
check('status', s['pon']['state'] == 'O5' and s['pon']['rx_dbm'] == -18.51 and s['half_bridge']['address'] == '100.64.0.2' and s['half_bridge']['mru'] == 1500 and s['half_bridge']['address6'] == '2001:db8:77:5:ffff:ffff:ffff:ff00' and s['half_bridge']['mtu6'] == s['half_bridge']['mtu'] and s['device']['slot'] == 0 and s['device']['ont'] == 'DPN-FX3060V' and s['host']['eeprom'] == 'on')
h = json.loads(cli('json', 'halfbridge'))
check('leases that have not ended', [(l['mac'], l['address'], l['host'], l['static']) for l in h['leases']] == [('02:00:00:00:00:02', '100.64.0.2', 'router', False)] and 200 < h['leases'][0]['seconds'] <= 270, h)
check('the prefix of the router', [(l['prefix'], l['router']) for l in h['prefixes']] == [('2001:db8:1200::/56', 'fe80::2')] and h['addresses'] == 1 and h['part'] == 56 and h['lease_time'] == 300 and h['subnet'] is None, h)
check('identity', s['ont'] == {'ip': '192.168.1.1', 'mask': '255.255.255.0', 'mac': '02:00:00:00:00:01', 'serial': 'TEST12345678'}, s['ont'])
check('counters beyond 32 bits', s['ports']['pon_rx_bytes'] == 987654321012 and s['pon']['ds_gem_idle'] == 11290000000000 and s['ports']['chip_mc'] == 65000)
check('the LAN port that is the host port', j['lan'] == 1)
check('the flow of the Half-Bridge', j['up_gems'][j['cpu_flow']] == 264 and j['olt'] == 'ALCL')
for word, text in (('router', 'no router connected'), ('refused', 'rejected by switch'), ('x', None), ('', None)):
    with open(R + '/proc/nijika_l34_route', encoding='ascii') as f:
        engine = f.read()
    with open(R + '/proc/nijika_l34_route', 'w', encoding='ascii') as f:
        f.write('off\n')
    with open(R + '/var/run/nijika/offload', 'w', encoding='ascii') as f:
        f.write(word + '\n')
    b = json.loads(cli('json', 'status'))['half_bridge']
    check(f'why the CPU routes: {word}', b['cpu_reason'] == (word if text else None) and not b['hardware'] and (text or 'CPU forwarding\n') in cli('status'), cli('status'))
    with open(R + '/proc/nijika_l34_route', 'w', encoding='ascii') as f:
        f.write(engine)
check('the switch routes: no reason', json.loads(cli('json', 'status'))['half_bridge']['cpu_reason'] is None)
check('status as text', 'Rx Power         : -18.51 dBm\n' in cli('status'))
for key, value in (('HALF_BRIDGE', 'yes'), ('PPPOE_VLAN', '0'), ('PPPOE_VLAN', '4095'), ('PPPOE_VLAN', '5x'), ('PPPOE_VLAN', '007'),
                   ('HALF_BRIDGE_DNS', '1.1.1.1; reboot'), ('HALF_BRIDGE_DNS', '1.1.1.1 '), ('HOST_MODE', '3'), ('GPON_SN', 'abcd12345678'),
                   ('OMCI_FWDOP', '0x1102'), ('OMCI_FWDOP', '0x1102:0x22'), ('OMCI_FWDOP', '0x1102:0x02,'), ('OMCI_FWDOP', '1102:02'), ('OMCI_FWDOP', ','.join(['0x1102:0x02'] * 13)), ('OMCI_OLT', 'nokia'),
                   ('VLAN_PBIT', '400'), ('VLAN_PBIT', '400:8'), ('VLAN_PBIT', '0:4'), ('VLAN_PBIT', '4095:4'), ('VLAN_PBIT', '400:4,'), ('VLAN_PBIT', '400: 4'), ('VLAN_PBIT', '400:44'), ('VLAN_PBIT', ' 400:4'),
                   ('VLAN_PBIT', '-1:4'), ('VLAN_PBIT', '40000:4'), ('VLAN_PBIT', ','.join(['400:4'] * 9)),
                   ('LAN_GATEWAY', '192.168.2.1'), ('LAN_GATEWAY', '192.168.1.1'), ('LAN_GATEWAY', 'x'), ('LAN_ROUTES', '10.0.0.0/8'), ('LAN_ROUTES', '10.0.0.1/8:192.168.1.2'), ('LAN_ROUTES', '0.0.0.0/0:192.168.1.2'),
                   ('LAN_ROUTES', '10.0.0.0/8:192.168.2.2'), ('LAN_ROUTES', '192.168.1.128/25:192.168.1.2'), ('LAN_ROUTES', '192.168.0.0/16:192.168.1.2'), ('LAN_ROUTES', '10.0.0.0/8:192.168.1.2,'), ('LAN_ROUTES', '10.0.0.0/33:192.168.1.2'),
                   ('LAN_ROUTES', '10.0.0.0/8:192.168.1.2;reboot'), ('LAN_ROUTES', ','.join(f'10.{i}.0.0/16:192.168.1.2' for i in range(9))), ('LAN_DNS', '1.1.1.1;x'), ('NTP_SERVER', 'a b c d'), ('NTP_SERVER', 'a;reboot'),
                   ('NTP_SERVER', '-x'), ('NTP_SERVER', 'a  b'), ('NTP_SERVER', '$(x)'), ('TIMEZONE', '+08:15'), ('TELNET', 'yes'),
                   ('ONT_PRESET', 'x'), ('PPPOE_USER', 'a\nPON=off'), ('PPPOE_USER', 'a' * 129), ('PON', 'off'), ('GPON_PLOAM_PASSWD', '12345678901'),
                   ('GPON_PLOAM_PASSWD', 'g' * 20), ('LAN_MAC', '02:00:00:00:01'), ('LAN_MAC', '01:00:00:00:00:01'), ('LAN_MAC', '0:200000000001'), ('LAN_MAC', '000000000000'),
                   ('LAN_IP', '192.168.1'), ('LAN_IP', '192.168.1.255'), ('LAN_IP', '192.168.1.0'), ('LAN_IP', '127.0.0.1'), ('LAN_IP', '224.0.0.1'), ('LAN_IP', '198.51.100.9'),
                   ('LAN_MASK', '255.0.255.0'), ('LAN_MASK', '31'), ('LAN_MASK', '7'), ('LAN_MASK', ''  + 'x'), ('LAN_MASK', '/'),
                   ('HALF_BRIDGE_SUBNET', '203.0.113.8'), ('HALF_BRIDGE_SUBNET', '203.0.113.9/29'), ('HALF_BRIDGE_SUBNET', '203.0.113.0/31'), ('HALF_BRIDGE_SUBNET', '192.168.0.0/23'), ('HALF_BRIDGE_SUBNET', '203.0.0.0/16'),
                   ('HALF_BRIDGE_SUBNET', '192.168.1.8/29'), ('HALF_BRIDGE_SUBNET', '203.0.113.8/29 '), ('HALF_BRIDGE_LEASE', '301'), ('ONT_VENDOR', 'hwtc'), ('ONT_VENDOR', 'HWT'),
                   ('ONT_OMCC', '200'), ('ONT_MODEL', 'a' * 21), ('ONT_LAN', '5'), ('OMCI_VEIP_SLOT_ID', '1'), ('OMCI_VEIP_SLOT_ID', '128'), ('OMCI_POTS_SLOT_ID', '255'), ('OMCI_REBOOT', '1'), ('BOSA_LASER_UNVERIFIED', '1'), ('LOID', 'a' * 25)):
    before = settings()
    check(f'refused: {key}={value!r}', cli('set', key, value, code=1) is not None and settings() == before)
with open(R + '/etc/config/nijika/settings', 'a', encoding='utf-8') as f:
    f.write('OWN_KEY=stays\n')
check('a value is saved, other lines stay', cli('set', 'PPPOE_VLAN', '621') and 'PPPOE_VLAN=621\n' in settings() and 'OWN_KEY=stays\n' in settings() and settings().count('PPPOE_VLAN') == 1)
check('only root reads the file', os.stat(R + '/etc/config/nijika/settings').st_mode & 0o777 == 0o600)
for key, value, kept in (('LAN_MAC', '02-00-5E-00-53-0A', '02:00:5e:00:53:0a'), ('LAN_MAC', '02005e00530b', '02:00:5e:00:53:0b'), ('LAN_MASK', '16', '255.255.0.0'), ('LAN_MASK', '/24', '255.255.255.0'),
                         ('LAN_MASK', '255.255.255.128', '255.255.255.128'), ('LAN_IP', '10.0.0.1', '10.0.0.1'), ('HALF_BRIDGE_SUBNET', '203.0.113.8/29', '203.0.113.8/29'), ('GPON_PLOAM_PASSWD', '0123456789abcdefABCD', '0123456789abcdefABCD'),
                         ('ONT_PRESET', 'custom', 'custom'), ('OMCI_FWDOP', '0x1102:0x02,0xe104:0x00', '0x1102:0x02,0xe104:0x00'), ('VLAN_PBIT', '400:4,621:0', '400:4,621:0'), ('NTP_SERVER', 'time.example 192.0.2.1', 'time.example 192.0.2.1'), ('TIMEZONE', '-03:30', '-03:30'), ('TELNET', 'on', 'on'), ('ONT_MODEL', 'My ONT', 'My ONT'), ('ONT_VENDOR', 'ZTEG', 'ZTEG')):
    check(f'kept as {kept}', cli('set', key, value) and f'\n{key}={kept}\n' in settings() and settings().count(key + '=') == 1, settings())
check('custom: the model is that of the settings', json.loads(cli('json', 'status'))['device']['ont'] == 'My ONT')
check('custom: a value that is not set is that of the default ONT', cli('get', 'ONT_SWVER1') == 'V5R019C00S105\n' and '* custom' in cli('ont'))
j = json.loads(cli('json', 'settings'))['onts']
check('the ONTs', len(j) > 60 and j[0]['name'] == 'hg8240h5' and j[0]['omcc'] == 176 and j[0]['pots'] == 2 and len({o['name'] for o in j}) == len(j))
check('the MTU of PPPoE is 1492 without a setting', cli('get', 'PPPOE_MTU').strip() == '1492')
check('back to the default', cli('set', 'PPPOE_VLAN') and 'PPPOE_VLAN' not in settings())
check('odd characters stay as they are', cli('set', 'PPPOE_PASSWORD', 'a"$(x)`\\ =&%') and 'PPPOE_PASSWORD=a"$(x)`\\ =&%\n' in settings())
with open(R + '/etc/config/nijika/settings', encoding='utf-8') as x:
    before = x.read()
seen = []
for value in ('on', 'ipv4', 'both', 'off'):     # on: from older test images
    with open(R + '/etc/config/nijika/settings', 'w', encoding='utf-8') as x:
        x.write(before + 'PPPOE_IGNORE_MAX_PAYLOAD=' + value + '\n')
    seen.append(cli('get', 'PPPOE_IGNORE_MAX_PAYLOAD').strip())
with open(R + '/etc/config/nijika/settings', 'w', encoding='utf-8') as x:
    x.write(before)
check('Ignore PPP-Max-Payload: three values, and the old one', seen == ['ipv4', 'ipv4', 'both', 'off'], seen)
check('no secret comes out', 'a"$(x)' not in cli('settings') + cli('get', 'PPPOE_PASSWORD') + cli('json', 'settings'))
def unis():
    return {v['vid']: ' '.join(v['unis']) for v in json.loads(cli('json', 'vlans'))['vlans']}


def without_rules():
    # No extended VLAN class (171) from the OLT, the filter of class 84 only
    with open(R + '/var/run/omcid.mib', encoding='ascii') as x:
        t, skip = [], False
        for l in x:
            skip = l.startswith('171/') or (skip and l.startswith(' '))
            t += [] if skip else [l]
    with open(R + '/var/run/omcid.mib', 'w', encoding='ascii') as x:
        x.writelines(t)
    return unis()


private = lambda: json.loads(cli('json', 'vlans'))['private_me']
unit('unifi')
known = {209: 'PPTP VEIP', 400: 'VEIP', 500: 'PPTP VEIP'}
check('the UNI of each VLAN, with class 171 and without', unis() == known and without_rules() == known, unis())
check('private classes: none of this vendor', private() == {'vendor': 'DLNK', 'enabled': True, 'classes': []}, private())
unit('maxis', 'hg8240h5')
known = {209: 'VEIP', 400: 'VEIP', 500: 'VEIP', 621: 'PPTP', 821: 'PPTP'}
check('a VLAN that a UNI has by the multicast GEM port only', unis() == known and without_rules() == known and ' 209  VEIP\n' in cli('vlan') and ' 621  PPTP\n' in cli('vlan'), unis())
check('private classes: a Huawei ONT at another OLT', private() == {'vendor': 'HWTC', 'enabled': True, 'classes': [350]}, private())
unit('time', 'f670l')
check('a line without class 171', unis() == {140: 'PPTP', 499: 'PPTP'}, unis())
check('private classes of ZTE', private()['vendor'] == 'ZTEG' and {247, 65282} & set(private()['classes']) and 350 not in private()['classes'], private())
for line, want in (('private HWTC off\n', {'vendor': 'HWTC', 'enabled': False, 'classes': []}), ('', None), ('private \n', None), ('private "<b> on 350\n', None),
                   ('private HWTC on 350 x 353\n', {'vendor': 'HWTC', 'enabled': True, 'classes': [350]}), ('private HWTC on' + ' 65535' * 300 + '\n', ...)):
    with open(R + '/var/run/omcid.stats', 'w', encoding='ascii') as x:
        x.write('requests 1\n' + line)
    check('private classes: ' + repr(line[:24]), private() == want or (want is ... and private()['classes'][0] == 65535), private())
unit('lab')
check('a line without VLANs', cli('vlan') == 'No VLAN configured by OLT, all VLANs are forwarded\n' and json.loads(cli('json', 'vlans'))['have'])
def tries():
    a = json.loads(cli('json', 'vlans'))
    return a['all_pass'], a['scan_vlans']


check('discovery, all VLANs pass: the usual ones, 500 once', tries() == (True, [500, 400, 209]), tries())
cli('set', 'PPPOE_VLAN', '621')
check('discovery: the VLAN of the settings first', tries() == (True, [621, 500, 400, 209]), tries())
cli('set', 'PPPOE_VLAN', '209')
check('discovery: no VLAN twice', tries() == (True, [209, 500, 400]), tries())
cli('set', 'PPPOE_VLAN')
with open(R + '/var/run/omcid.bridge', encoding='ascii') as f:
    bridge = f.read()
with open(R + '/var/run/omcid.bridge', 'w', encoding='ascii') as f:
    f.write(bridge.replace('rule up tag yes vid -1', 'rule up tag yes vid 7'))
check('discovery: nothing to try when not all pass', tries() == (False, []) and cli('vlan') == 'No VLAN configured by OLT\n', tries())
unit('unifi')
queues = {e[1]: e for e in json.loads(cli('json', 'mib'))['entities'] if e[0] == 277}
check('mib: what the OLT wrote, and the priority of the queue is not in it', {q[4] for q in queues.values()} == {0, 0x0300} and all(len(q[2]) == 16 for q in queues.values()), {hex(k): hex(q[4]) for k, q in queues.items() if q[4]})
check('vlans: the P-bit and who wants it', json.loads(cli('json', 'vlans'))['marks'] == [[400, 4, 'Unifi']], json.loads(cli('json', 'vlans'))['marks'])
h = json.loads(cli('json', 'hood'))
check('hood: what the OLT asked', h['omci']['requests'] == 355 and h['omci']['failed'] == 8 and sum(n for _, n in h['omci']['types']) == 355 and
      {c['answer'] for c in h['omci']['classes']} == {'known', 'fake'} and [c['class'] for c in h['omci']['classes'] if c['answer'] == 'fake'] == [1024], h['omci'])
m = h['module']
check('hood: the module and its limits', m['vendor'] == 'EXAMPLE OPTICS' and m['limits']['temperature_mc'] == [95000, -45000, 90000, -40000] and m['limits']['supply_uv'][2:] == [3500000, 3100000] and
      m['limits']['rx_nw'][3] == 1600 and not m['external'], m)
with open(R + '/proc/nijika_module', encoding='ascii') as f:
    kept = f.read()
with open(R + '/proc/nijika_module', 'w', encoding='ascii') as f:
    f.write('a0 ' + '00' * 256 + '\na2 ' + '00' * 96 + '1dd27e95' + '00' * 156 + '\n')
check('hood: a blank module is no data', json.loads(cli('json', 'hood'))['module'] == {'blank': True}, json.loads(cli('json', 'hood'))['module'])
with open(R + '/proc/nijika_module', 'w', encoding='ascii') as f:
    f.write(kept)
check('hood: the drivers, and no identity', h['bridge']['queues'][5] == [5, 2, 0] and ['nijika-gpon', 5514] in h['irqs'] and h['pon']['laser_driver'] == '0x6a' and not {'serial', 'password'} & set(h['pon']), h['pon'])
for f in ('proc/nijika_module', 'proc/nijika_bridge', 'proc/interrupts', 'var/run/omcid.stats'):
    with open(f'{R}/{f}', 'rb') as x:
        data = x.read()
    for bad in (b'', data[:len(data) // 2], b'a0 zz\na2 \n', bytes(range(1, 256)) * 4):
        with open(f'{R}/{f}', 'wb') as x:
            x.write(bad)
        check(f'hood: a damaged {f}', json.loads(cli('json', 'hood')) is not None)
    with open(f'{R}/{f}', 'wb') as x:
        x.write(data)
os.unlink(R + '/var/run/omcid.mib')
check('no data yet', json.loads(cli('json', 'vlans')) and json.loads(cli('json', 'mib')) == {'entities': []})
shutil.rmtree(R + '/proc')
shutil.rmtree(R + '/var/run')
s = json.loads(cli('json', 'status'))
check('nothing there: null and not a made-up value', s['pon']['rx_dbm'] is None and s['pon']['state'] is None and s['half_bridge']['address'] is None and s['half_bridge']['address6'] is None, s)
unit('unifi')
with open(R + '/var/run/omcid.mib', encoding='ascii') as f:
    good = f.read()
rnd = random.Random(1)
for i in range(60):    # a damaged file: any answer, but a complete one
    b = bytearray(good.encode())
    for _ in range(40):
        b[rnd.randrange(len(b))] = rnd.choice(b' \n:/0fx9' + bytes([255]))
    with open(R + '/var/run/omcid.mib', 'wb') as f:
        f.write(b[:rnd.randrange(len(b))])
    if not all(json.loads(cli('json', x) or 'null') for x in ('vlans', 'mib')):
        check('damaged entities', False, i)
        break
else:
    check('damaged entities', True)
with open(R + '/var/run/omcid.mib', 'w', encoding='ascii') as f:
    f.write(good)

# ---- NTP
s = json.loads(cli('json', 'status'))
check('time: what the client wrote', s['time']['server'] == '162.159.200.1' and s['time']['stratum'] == 3 and s['time']['offset_ms'] == 12 and 190 < s['time']['age'] < 260 and s['time']['ntp'] is True, s['time'])
if sys.byteorder == 'big' or 'qemu' in ' '.join(sys.argv):
    check('routes', json.loads(cli('json', 'route'))['routes'] == [['0.0.0.0', 0, '192.168.1.254', 'eth0'], ['10.0.0.0', 8, '192.168.1.2', 'eth0'], ['192.168.1.0', 24, '', 'eth0']], cli('json', 'route'))
if '--test-build' in os.environ.get('NIJIKA_TEST', ''):
    MARK8 = '1122334455667788'

    def answer(sec=1800000000, first=0x24, stratum=2, mark=MARK8, later=0):
        t = lambda x: ((x + 2208988800) & 0xffffffff).to_bytes(4, 'big') + b'\x80\0\0\0'
        return (bytes([first, stratum, 6, 0xe9]) + bytes(20) + bytes.fromhex(mark) + t(sec) + t(sec + later)).hex()

    def ntp(a, sent=5000000, got=5040000):
        return cli('ntp', a, MARK8, str(sent), str(got)).strip()

    check('NTP: the step from 1970', ntp(answer()) == f'{1800000000500000 - 5020000} 2', ntp(answer()))
    check('NTP: a clock that is right', ntp(answer(), 1800000000500000, 1800000000500000) == '0 2')
    check('NTP: after 2036, the next era', ntp(answer(2085978497)) == f'{2085978497500000 - 5020000} 2', ntp(answer(2085978497)))
    for name, a in (('short', answer()[:90]), ('another mark', answer(mark='00' * 8)), ('a question', answer(first=0x23)), ('not synchronized', answer(first=0xe4)),
                    ('stratum 0', answer(stratum=0)), ('stratum 16', answer(stratum=16)), ('1999', answer(930000000)), ('2150', answer(5680000000)), ('sent before it came', answer(later=-5))):
        check(f'NTP: refused, {name}', not ntp(a)[:1].isdigit() and not ntp(a).startswith('-'), ntp(a))
    HBD = R + '/var/run/halfbridge/'
    os.makedirs(HBD, exist_ok=True)
    keep = {}
    for f, t in (('leases', '300 02:00:00:00:00:02 100.64.0.2 0 router\n0 02:00:00:00:00:03 100.64.0.3 1 -\n'), ('leases6', '310 00030001020000000002 00000001 2001:db8::/56 fe80::2 0\n'),
                 ('keep6', '2001:db8::/56 0000001A\n310 0003 00000001 2001:db8::/56 fe80::2 0\n'), ('lifetimes6', '400 500 40 50\n'), ('state', 'ST=up\nWANIP=100.64.0.2\nSINCE=20\nMTU=1492\n'),
                 ('../nijika/prefix', 'PD=2001:db8::/56\nPREF=400\nVALID=500\nDNS=2001:db8::53\nRA=2001:db8:5::/64\nRAPREF=40\nRAVALID=50\n')):
        if os.path.exists(HBD + f):
            with open(HBD + f, encoding='ascii') as x:
                keep[f] = x.read()
        with open(HBD + f, 'w', encoding='ascii') as x:
            x.write(t)
    cli('ntp', 'move', '1000')
    after = {}
    for f in ('leases', 'leases6', 'keep6', 'lifetimes6', 'state', '../nijika/prefix'):
        with open(HBD + f, encoding='ascii') as x:
            after[f] = x.read()
        if f in keep:
            with open(HBD + f, 'w', encoding='ascii') as x:
                x.write(keep[f])
        else:
            os.unlink(HBD + f)
    check('NTP: the times of the Half-Bridge move with the clock', after == {'leases': '1300 02:00:00:00:00:02 100.64.0.2 0 router\n0 02:00:00:00:00:03 100.64.0.3 1 -\n',
          'leases6': '1310 00030001020000000002 00000001 2001:db8::/56 fe80::2 0\n', 'keep6': '2001:db8::/56 0000001A\n1310 0003 00000001 2001:db8::/56 fe80::2 0\n', 'lifetimes6': '1400 1500 1040 1050\n',
          'state': 'ST=up\nWANIP=100.64.0.2\nSINCE=1020\nMTU=1492\n', '../nijika/prefix': 'PD=2001:db8::/56\nPREF=1400\nVALID=1500\nDNS=2001:db8::53\nRA=2001:db8:5::/64\nRAPREF=1040\nRAVALID=1050\n'}, after)

# ---- the answer of a PPPoE server
if '--test-build' in os.environ.get('NIJIKA_TEST', ''):
    MARK = '4e' * 8

    def tag(kind, data):
        return kind.to_bytes(2, 'big') + len(data).to_bytes(2, 'big') + data

    def pado(tags, code=7, length=None, session=0):
        return (b'\2\0\0\0\0\1\2\0\0\0\0\2\x88\x63\x11' + bytes([code]) + session.to_bytes(2, 'big') +
                (len(tags) if length is None else length).to_bytes(2, 'big') + tags).hex()

    mark = tag(0x103, bytes.fromhex(MARK))
    right = tag(0x101, b'') + tag(0x102, b'BNG 1<b>') + mark
    check('PADO', cli('pado', MARK, pado(right)) == 'BNG_1<b>|\n', cli('pado', MARK, pado(right)))
    for name, frame in (('without our mark', pado(tag(0x102, b'x'))), ('PADS', pado(right, 0x65)), ('longer than the frame', pado(right, length=200)),
                        ('a tag past the end', pado(right[:-3])), ('in a session', pado(right, session=5)), ('short', pado(right)[:30])):
        check('no PADO: ' + name, cli('pado', MARK, frame, code=1) is not None)
    for i in range(200):
        b = bytearray(bytes.fromhex(pado(right)))
        b[rnd.randrange(14, len(b))] = rnd.randrange(256)
        cli('pado', MARK, b.hex())

# ---- the server
with socket.socket() as p:
    p.bind(('127.0.0.1', 0))
    PORT = p.getsockname()[1]
ME = f'127.0.0.1:{PORT}'
err = open(tmp.name + '/err', 'w+', encoding='utf-8')
SIX = f'[::1]:{PORT}'
try:
    with socket.socket(socket.AF_INET6) as p:
        p.bind(('::1', PORT))
except OSError:
    SIX = None
    print('SKIP  the web server on IPv6: this system has no ::1')
webd = subprocess.Popen(NIJIKA + ['webd', '-R', R, '-l', ME] + (['-l', f'[0:0::1]:{PORT}'] if SIX else []) + ['-w', R + '/www'], stderr=err)
atexit.register(webd.kill)    # also when this script fails: the caller waits for the end of its output
os.makedirs(R + '/www', exist_ok=True)
with open(R + '/www/index.html.gz', 'wb') as f:
    f.write(TEST)


def raw(data, slow=False, to='127.0.0.1'):
    for _ in range(100):
        try:
            c = socket.create_connection((to, PORT), 5)
            break
        except ConnectionRefusedError:
            time.sleep(.05)
    out = b''
    with c:
        try:
            for part in ([data[i:i + 7] for i in range(0, len(data), 7)] if slow else [data]):
                c.sendall(part)
            while (b := c.recv(65536)):
                out += b
        except (ConnectionResetError, BrokenPipeError, socket.timeout):
            pass
    return out


def ask(path, form=None, cookie=None, head=None, method=None, slow=False, to='127.0.0.1'):
    h = {'Host': ME}
    body = b''
    if form is not None:
        body = urllib.parse.urlencode(form).encode()
        h |= {'Origin': 'http://' + ME, 'X-Nijika': '1', 'Content-Length': str(len(body))}
    if cookie:
        h['Cookie'] = cookie
    h |= head or {}
    a = raw((f"{method or ('GET' if form is None else 'POST')} {path} HTTP/1.1\r\n" + ''.join(f'{k}: {v}\r\n' for k, v in h.items() if v is not None) + '\r\n').encode() + body, slow, to)
    top, _, rest = a.partition(b'\r\n\r\n')
    return int(top.split()[1]) if top else 0, top.decode('latin-1'), rest


def data(a):
    return json.loads(a[2])


a = ask('/')
check('the first page', a[0] == 200 and a[2] == TEST and 'Content-Encoding: gzip' in a[1] and "default-src 'none'" in a[1], a)
for path in ('/../etc/shadow', '/%2e%2e/etc/shadow', '/etc/shadow', '/.html', '/index.html.gz', '/x.html', '//index.html', '/index.html/', '/api/', '/api/nothing'):
    check('no page ' + path, ask(path)[0] in (401, 404), ask(path)[:1])
for path in ('capture', 'ponlog/0', 'report', 'status', 'halfbridge', 'settings', 'vlans', 'mib', 'log'):
    check(f'{path} needs a session', ask('/api/' + path)[0] == 401)
check('a change needs a session', ask('/api/settings', {'HALF_BRIDGE': 'off'})[0] == 401 and ask('/api/reboot', {})[0] == 401)
check('no password: not told before the sign-in', data(ask('/api/session'))['no_password'] is None)
check('no other user', ask('/api/login', {'username': 'admin', 'password': ''})[0] == 401 and ask('/api/login', {'password': ''})[0] == 401)
a = ask('/api/login', {'username': 'root', 'password': ''})
cookie = a[1].split('Set-Cookie: ')[1].split(';')[0]
check('the version before the sign-in, for the login page', data(ask('/api/session'))['version'] == 'nijika-r00-000000-preview')
n = ask('/api/ponlog/26', cookie=cookie)[2].decode().splitlines()
check('PON Logger: the lines after a number', [x.split()[0] for x in n] == ['27', '28'] and ask('/api/ponlog/28', cookie=cookie)[0] == 200, n)
c = data(ask('/api/capture', cookie=cookie))
check('capture', c['phase'] == 'o5_settling' and 700000 < c['ready_in'] <= 800000 and c['attempt'] == 1 and c['recording'] is True, c)
r = ask('/api/report', cookie=cookie)
check('report by the web', r[0] == 200 and 'attachment; filename=' in r[1] and b'not-a-real-one' not in r[2] and b'TEST12345678' not in r[2] and b'user@isp' not in r[2])
check('signed in', a[0] == 200 and 'HttpOnly' in a[1] and 'SameSite=Strict' in a[1])
check('no password: told after it', data(ask('/api/session', cookie=cookie))['no_password'] is True)
check('a request in small pieces', ask('/api/status', cookie=cookie, slow=True)[0] == 200)
check('no other name for this unit', ask('/api/status', cookie=cookie, head={'Host': 'evil.example'})[0] == 403)
for host, code in (('127.0.0.1', 200), ('127.0.0.1:8000', 200), ('localhost:8000', 200), ('LocalHost', 200), ('localhost.evil.example', 403), ('127.0.0.1.evil.example:80', 403),
                   ('127.0.0.10:80', 403), ('127.0.0.2:80', 403), ('localhost:', 403), ('localhost:80a', 403), ('localhost:123456', 403), ('localhost:80:80', 403), ('evil@localhost', 403)):
    check('SSH tunnel, Host is ' + host, ask('/api/status', cookie=cookie, head={'Host': host})[0] == code)
far = {'Host': 'localhost:8000', 'Origin': 'http://localhost:8000'}
check('SSH tunnel: a change needs the same origin, with its port', all(ask('/api/settings', {'OFFLOAD': 'off'}, cookie, far | {'Origin': o})[0] == 403 for o in
      ('http://localhost:9000', 'http://localhost', 'http://127.0.0.1:8000', 'http://evil.example')) and 'OFFLOAD' not in settings() and
      ask('/api/settings', {'OFFLOAD': 'bad'}, cookie, far)[0] == 400)
if SIX:
    for name, host, code in (('its address', SIX, 200), ('another form of it', f'[0:0:0:0:0:0:0:1]:{PORT}', 200), ('a zone', f'[::1%25lo]:{PORT}', 200),
                             ('no port', '[::1]', 403), ('another port', '[::1]:1', 403), ('another address', f'[::2]:{PORT}', 403),
                             ('no address', f'[]:{PORT}', 403), ('no end', '[::1', 403), ('IPv4 in it', f'[127.0.0.1]:{PORT}', 403),
                             ('a long one', '[' + '1' * 300 + ']', 403), ('a long rest', '[::1]' + ':' * 300, 403)):
        check('IPv6, Host is ' + name, ask('/api/status', cookie=cookie, head={'Host': host}, to='::1')[0] == code, host)
    six = {'Host': SIX, 'Origin': 'http://' + SIX}
    check('IPv6: a change needs the same origin', ask('/api/settings', {'OFFLOAD': 'off'}, cookie, six | {'Origin': 'http://' + ME}, to='::1')[0] == 403 and
          'OFFLOAD' not in settings() and ask('/api/settings', {'OFFLOAD': 'bad'}, cookie, six, to='::1')[0] == 400)
for name, h in (('without an origin', {'Origin': None}), ('from another origin', {'Origin': 'http://evil.example'}), ('without the mark', {'X-Nijika': None})):
    check('no change ' + name, ask('/api/settings', {'OFFLOAD': 'off'}, cookie, h)[0] == 403 and 'OFFLOAD' not in settings())

# ---- the variants of the image
def release(variant):
    with open(R + '/etc/nijika-release', encoding='ascii') as x:
        t = [l for l in x if not l.startswith('variant=')]
    with open(R + '/etc/nijika-release', 'w', encoding='ascii') as x:
        x.writelines(t + [f'variant={variant}\n'])


def on_pages():
    return {x['key'] for x in data(ask('/api/settings', cookie=cookie))['settings']}


LOCKED = ('ONT_PRESET', 'ONT_VENDOR', 'ONT_VEIP', 'UNI_PORT', 'UNI_FIRST', 'OMCI_FAKE_OK', 'OMCI_OLT', 'OMCI_REBOOT', 'OMCI_FWDOP', 'OMCI_VEIP', 'OLT_SW_DOWNLOAD', 'VLAN_PBIT',
          'GPON_KEEP_DISABLE', 'GPON_DYING_GASP', 'GPON_MCAST_DROP', 'BOSA_LASER_UNVERIFIED', 'TELNET')
release('dev')
every_key = on_pages()
check('dev: all settings', set(LOCKED) <= every_key and data(ask('/api/session', cookie=cookie))['oem'] is False)
release('oem')
check('oem: the locked settings are not on the pages', not set(LOCKED) & on_pages() and {'GPON_SN', 'GPON_PLOAM_PASSWD', 'LOID', 'NEIGHBOR', 'HALF_BRIDGE', 'LAN_IP'} <= on_pages() and
      not {k for k in on_pages() if k.startswith(('ONT_', 'OMCI_', 'UNI_', 'BOSA_'))} and data(ask('/api/session', cookie=cookie))['oem'] is True)
before = settings()
for key, value in (('BOSA_LASER_UNVERIFIED', 'on'), ('TELNET', 'on'), ('ONT_PRESET', 'custom'), ('OMCI_REBOOT', 'on')):
    a = ask('/api/settings', {'OFFLOAD': 'off', key: value}, cookie)
    check('oem: the server refuses ' + key, a[0] == 400 and 'not available' in a[2].decode() and settings() == before, a)
check('oem: the command line has all', cli('set', 'OMCI_REBOOT', 'on') and 'OMCI_REBOOT=on\n' in settings() and cli('set', 'OMCI_REBOOT') is not None and
      {x['key'] for x in json.loads(cli('json', 'settings'))['settings']} == every_key | {'DEVELOPER_OPTIONS'})

# ---- Developer Options: the agreement is in the U-Boot environment, the switch in the settings
def developer(form=None, **more):
    a = ask('/api/developer', form, cookie, **more)
    return (a[0], data(a)) if form is not None else data(a)


def agreement():
    return cli('nv', 'getenv', 'nijika_devopt').strip()


def shows():
    return data(ask('/api/session', cookie=cookie))['developer'], set(LOCKED) & on_pages()


CLOSED, OPEN = (False, set()), (True, set(LOCKED) - {'BOSA_LASER_UNVERIFIED'})
before, uboot = settings(), cli('nv', 'getenv', 'sw_commit')
check('Developer Options: off at first', developer() == {'available': True, 'enabled': False, 'agreed': None} and shows() == CLOSED and agreement() == '')
check('Developer Options: a session is needed', ask('/api/developer')[0] == 401 and ask('/api/developer', {'enabled': 'on', 'agree': 'yes'})[0] == 401)
for name, form, code in (('no agreement', {'enabled': 'on'}, 409), ('another answer', {'enabled': 'on', 'agree': 'on'}, 409), ('an empty one', {'enabled': 'on', 'agree': ''}, 409),
                         ('no value', {'agree': 'yes'}, 400), ('a wrong value', {'enabled': '1', 'agree': 'yes'}, 400)):
    check('Developer Options: refused, ' + name, developer(form)[0] == code and agreement() == '' and settings() == before and shows() == CLOSED)
check('Developer Options: refused, another origin', ask('/api/developer', {'enabled': 'on', 'agree': 'yes'}, cookie, {'Origin': 'http://evil.example'})[0] == 403 and agreement() == '')
check('Developer Options: not by the settings of the pages', ask('/api/settings', {'DEVELOPER_OPTIONS': 'on'}, cookie)[0] == 400 and settings() == before)
cli('set', 'DEVELOPER_OPTIONS', 'on')
check('Developer Options: the setting alone has no effect', shows() == CLOSED and not developer()['enabled'])
cli('set', 'DEVELOPER_OPTIONS')
check('Developer Options: on', developer({'enabled': 'on', 'agree': 'yes'})[0] == 200 and shows() == OPEN and developer()['enabled'], shows())
first = agreement()
check('Developer Options: date and version are recorded', re.fullmatch(r'nijika_devopt=20\d\d-\d\d-\d\d,nijika-r00-000000-preview', first) and cli('nv', 'getenv', 'sw_commit') == uboot and
      developer()['agreed'] == {'date': first[14:24], 'version': 'nijika-r00-000000-preview'}, first)
check('Developer Options: a setting can be saved', ask('/api/settings', {'OMCI_REBOOT': 'ack'}, cookie)[0] == 200 and 'OMCI_REBOOT=ack\n' in settings())
check('Developer Options: still refused, the laser', ask('/api/settings', {'BOSA_LASER_UNVERIFIED': 'on'}, cookie)[0] == 400 and 'BOSA' not in settings())
check('Developer Options: Telnet', ask('/api/settings', {'TELNET': 'on'}, cookie)[0] == 200 and 'TELNET=on\n' in settings() and '"enabled":true' in cli('json', 'developer'))
check('Developer Options: off again, the settings stay', developer({'enabled': 'off'})[0] == 200 and shows() == CLOSED and 'OMCI_REBOOT=ack\n' in settings() and 'DEVELOPER' not in settings() and
      ask('/api/settings', {'OMCI_REBOOT': 'on'}, cookie)[0] == 400 and ask('/api/settings', {'TELNET': 'on'}, cookie)[0] == 400 and agreement() == first and '"enabled":false' in cli('json', 'developer'))
os.remove(R + '/etc/config/nijika/settings')	# all settings are gone
check('Developer Options: the agreement is still there without the settings', developer() == {'available': True, 'enabled': False, 'agreed': {'date': first[14:24], 'version': 'nijika-r00-000000-preview'}} and
      developer({'enabled': 'on'})[0] == 200 and shows() == OPEN and agreement() == first)
developer({'enabled': 'off'})
with open(R + '/etc/config/nijika/settings', 'w', encoding='utf-8') as x:
    x.write(before)
release('dev')
check('Developer Options: not in dev', developer({'enabled': 'on', 'agree': 'yes'})[0] == 409 and developer()['available'] is False and shows()[1] == set(LOCKED))
for name in ('shadow', 'shadow.default'):
    shutil.copy(R + '/etc/' + name, tmp.name + '/' + name) if os.path.exists(R + '/etc/' + name) else None
with open(R + '/etc/shadow', encoding='ascii') as x:
    now = x.read()
with open(R + '/etc/shadow.default', 'w', encoding='ascii') as x:
    x.write(now)
state = data(ask('/api/session', cookie=cookie))
check('the password of the image is still in use', state['default_password'] is (not state['no_password']), state)
with open(R + '/etc/shadow.default', 'w', encoding='ascii') as x:
    x.write('root:$6$other$hash:0:0:99999:7:::\n')
check('another one than that of the image', data(ask('/api/session', cookie=cookie))['default_password'] is False and data(ask('/api/session'))['default_password'] is None)

# ---- the image that the OLT sent
IMG = bytes(range(256)) * 300
os.makedirs(R + '/var/olt', exist_ok=True)


def olt_flash():
    return data(ask('/api/olt-image/state', cookie=cookie))


def olt_image(state, stored, kind='other'):
    with open(R + '/var/olt/info', 'w', encoding='ascii') as x:
        x.write(f'state {state}\nstored {stored}\nreason {"-" if stored else "memory"}\nkind {kind}\nsize {len(IMG)}\ncrc 0123abcd\nat 5\n')
    if stored:
        with open(R + '/var/olt/image', 'wb') as x:
            x.write(IMG)


check('no image of the OLT', olt_flash() is None and ask('/api/olt-image', cookie=cookie)[0] == 404)
olt_image('complete', 1)
i = olt_flash()
check('image of the OLT: its state', (i['state'], i['stored'], i['reason'], i['size'], i['crc']) == ('complete', True, None, len(IMG), '0123abcd') and i['age'] > 0, i)
check('image of the OLT: needs a session', ask('/api/olt-image')[0] == 401 and ask('/api/olt-image/state')[0] == 401)
a = ask('/api/olt-image', cookie=cookie)
check('image of the OLT: the download', a[0] == 200 and a[2] == IMG and f'Content-Length: {len(IMG)}' in a[1] and 'filename="olt-image-0123abcd.bin"' in a[1], a[:2])
check('image of the OLT: again, and other pages after it', ask('/api/olt-image', cookie=cookie)[2] == IMG and ask('/')[0] == 200)
olt_image('complete', 1, 'voip')
check('image of the OLT: XML', 'filename="olt-image-0123abcd.xml"' in ask('/api/olt-image', cookie=cookie)[1] and olt_flash()['kind'] == 'voip')
check('image of the OLT: delete needs our page', ask('/api/olt-image/delete', {}, cookie, {'X-Nijika': None})[0] == 403 and olt_flash()['stored'])
check('image of the OLT: deleted', ask('/api/olt-image/delete', {}, cookie)[0] == 200 and olt_flash() is None and not os.path.exists(R + '/var/olt/image'))
olt_image('receiving', 0)
check('image of the OLT: no delete while it comes', ask('/api/olt-image/delete', {}, cookie)[0] == 409 and olt_flash()['state'] == 'receiving')
olt_image('complete', 0)
check('image of the OLT: no copy', olt_flash()['reason'] == 'memory' and not olt_flash()['stored'] and ask('/api/olt-image/delete', {}, cookie)[0] == 200)

check('a change', ask('/api/settings', {'OFFLOAD': 'off', 'PPPOE_USER': '\xfc & \xf6=1'}, cookie)[0] == 200 and 'OFFLOAD=off\nPPPOE_USER=\xfc & \xf6=1\n' in settings())
check('all or nothing', ask('/api/settings', {'OFFLOAD': 'on', 'PPPOE_VLAN': '9999'}, cookie)[0] == 400 and 'OFFLOAD=off' in settings())
check('no key twice', ask('/api/settings', [('OFFLOAD', 'on'), ('OFFLOAD', 'off')], cookie)[0] == 400)
check('the address: a trial, and not one that is wrong', ask('/api/settings', {'LAN_IP': '192.168.1.0'}, cookie)[0] == 400 and data(ask('/api/settings', {'LAN_IP': '192.168.1.9', 'LAN_MASK': '25'}, cookie))['confirm_seconds'] > 0 and
      'LAN_IP=192.168.1.9\nLAN_MASK=255.255.255.128\n' in settings() and ask('/api/revert', {}, cookie)[0] == 200 and 'LAN_IP' not in settings())
check('no secret by the API', b'not-a-real-one' not in ask('/api/settings', cookie=cookie)[2])

# The change that can cut off the user: back without an answer
before = settings()
a = data(ask('/api/settings', {'HALF_BRIDGE': 'off'}, cookie))
check('a trial', a['confirm_seconds'] > 0 and 'HALF_BRIDGE=off' in settings())
if a['confirm_seconds'] < 10:
    time.sleep(a['confirm_seconds'] + 2)
    check('nobody confirmed: back', settings() == before and data(ask('/api/session', cookie=cookie))['confirm_seconds'] == 0, settings())
else:
    ask('/api/revert', {}, cookie)
    check('taken back', settings() == before, settings())
ask('/api/settings', {'HALF_BRIDGE': 'off'}, cookie)
check('confirmed', ask('/api/confirm', {}, cookie)[0] == 200 and not os.path.exists(R + '/etc/config/nijika/settings.before'))
time.sleep(4 if a['confirm_seconds'] < 10 else 0)
check('and it stays', 'HALF_BRIDGE=off' in settings())

# Password
other = ask('/api/login', {'username': 'root', 'password': ''})[1].split('Set-Cookie: ')[1].split(';')[0]
check('too short a password', ask('/api/password', {'old': '', 'new': 'short'}, cookie)[0] == 400)
check('a password', ask('/api/password', {'old': '', 'new': 'a long one: \xfc'}, cookie)[0] == 200)
with open(R + '/etc/config/nijika/shadow', encoding='utf-8') as f:
    line = f.read()
check('SHA-512, for root', line.startswith('root:$6$') and line.endswith(':0:0:99999:7:::\n'), line[:8])
check('the other session ended, this one not', ask('/api/status', cookie=other)[0] == 401 and ask('/api/status', cookie=cookie)[0] == 200)
shutil.copy(R + '/etc/config/nijika/shadow', R + '/etc/shadow')
check('the old password is wrong now', ask('/api/login', {'username': 'root', 'password': ''})[0] == 401)
check('the new one is right', ask('/api/login', {'username': 'root', 'password': 'a long one: \xfc'})[0] == 200)
codes = [ask('/api/login', {'username': 'root', 'password': 'guess'})[0] for _ in range(5)]
check('a pause after wrong passwords', codes[0] == 401 and codes[-1] == 429, codes)
check('log out', ask('/api/logout', {}, cookie)[0] == 200 and ask('/api/status', cookie=cookie)[0] == 401)

# Requests that are wrong
H = f'Host: {ME}\r\n'.encode()
for name, r, want in (('no host', b'GET / HTTP/1.1\r\n\r\n', 400), ('no version', b'GET /\r\n' + H + b'\r\n', 400), ('no path', b'GET\r\n' + H + b'\r\n', 400),
                      ('two lengths', b'POST /api/login HTTP/1.1\r\n' + H + b'Content-Length: 1\r\nContent-Length: 2\r\n\r\nab', 400),
                      ('a negative length', b'POST /api/login HTTP/1.1\r\n' + H + b'Content-Length: -1\r\n\r\n', 400),
                      ('chunks', b'POST /api/login HTTP/1.1\r\n' + H + b'Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n', 400),
                      ('a body that is too long', b'POST /api/login HTTP/1.1\r\n' + H + b'Content-Length: 99999\r\n\r\n', 413),
                      ('a head that is too long', b'GET / HTTP/1.1\r\n' + H + b'X: ' + b'a' * 9000 + b'\r\n\r\n', 413),
                      ('another method', b'DELETE / HTTP/1.1\r\n' + H + b'\r\n', 405), ('a zero', b'GET /\0 HTTP/1.1\r\n' + H + b'\r\n', 400)):
    a = raw(r)
    check('wrong request: ' + name, not a or a.startswith(b'HTTP/1.1 %d' % want), a[:60])
whole = b'POST /api/login HTTP/1.1\r\n' + H + f'Origin: http://{ME}\r\nX-Nijika: 1\r\nContent-Length: 10\r\n\r\npassword=%'.encode()
for i in range(250):
    b = bytearray(whole)
    for _ in range(rnd.randrange(1, 5)):
        k = rnd.randrange(len(b))
        b[k:k + rnd.randrange(3)] = rnd.randbytes(rnd.randrange(3))
    with socket.create_connection(('127.0.0.1', PORT), 5) as c:
        c.sendall(b)
check('alive after 250 broken requests', webd.poll() is None and ask('/')[0] == 200)
idle = [socket.create_connection(('127.0.0.1', PORT), 5) for _ in range(20)]
time.sleep(11)
check('20 connections that say nothing do not stop it', ask('/')[0] == 200)
for c in idle:
    c.close()
webd.kill()
webd.wait()
err.seek(0)
text = err.read()
check('no error of the sanitizers in webd', 'Sanitizer' not in text and 'runtime error' not in text, text[:600])
print(f'nijika: {passed} passed, {failed} failed')
sys.exit(failed > 0)
