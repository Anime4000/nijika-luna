#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Makes the C table of the switch driver from kernel/tables.

    tools/switch-table.py <kernel/tables> <output>

One line is two words: what to write, and the value. switch.c has the meaning of the
upper bits. The parts for the GPON MAC and the I2C of the optics are for stage 4.
"""
import re
import sys

REG, SOC, VLAN_ROW, VLAN_FILL, CLS_FILL = range(5)
LATER = {'gpon', 'rxsd', 'i2c', 'i2cen'}


def records(path):
    text = open(path, encoding='ascii').read()
    lines = [l.split('#')[0].split() for l in text.splitlines()]
    lines = [l for l in lines if l]
    want = int(re.search(r'records=(\d+)', text)[1])
    if len(lines) != want:
        sys.exit(f'{path}: {len(lines)} records, the header says {want}')
    for l in lines:
        yield l[0], l[1], dict(f.split('=', 1) for f in l[2:])


def convert(part, kind, f):
    def num(name):
        return int(f[name], 16)
    if kind == 'REG' and num('off') < 0xf10000 and num('off') % 4 == 0:
        return REG, num('off'), num('val')
    if kind == 'SOC' and 0xb8000000 <= num('off') < 0xb8004000:
        return SOC, num('off') - 0xb8000000, num('val')
    if kind == 'TABLE' and f['table'] == '23' and f['n'] == '1':
        return VLAN_ROW, num('idx'), num('words')
    if kind == 'CALL' and f['fill'] == 'vlan_members':
        return VLAN_FILL, num('first'), int(f['count'])
    if kind == 'CALL' and f['fill'] in ('cf_rules', 'cf_rules_actions'):
        if num('first') != 0 or f['count'] != '256':
            sys.exit(f'{part}: a fill of {f} is not known')
        return CLS_FILL, int(f['fill'] == 'cf_rules_actions'), num('words')
    sys.exit(f'{part}: a record {kind} {f} is not known')


def main():
    tables, out = sys.argv[1:]
    rows = []
    for name in 'board', 'sdkinit':
        for part, kind, f in records(f'{tables}/{name}.txt'):
            if part not in LATER:
                rows.append(convert(part, kind, f))
    with open(out, 'w', encoding='ascii') as o:
        o.write('/* Made by tools/switch-table.py from kernel/tables. Its notices apply. */\n')
        for kind, where, value in rows:
            o.write(f'{{ {kind << 28 | where:#010x}, {value:#010x} }},\n')
    print(f'{len(rows)} records')


if __name__ == '__main__':
    main()
