#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""Makes the C tables of the switch and the GPON driver from kernel/tables.

    tools/switch-table.py <kernel/tables> <output directory>

One line is two words: what to write, and the value. switch.c and gpon.c have the
meaning of the upper bits.
"""
import re
import sys

REG, SOC, VLAN_ROW, VLAN_FILL, CLS_FILL = range(5)
SERIAL, RESET_END = 2, 3    # in place of the table kinds, for the GPON driver
PON = {'gpon', 'rxsd', 'i2c', 'i2cen'}

I2C_SETUP = {0x23008, 0x23018}
MAC_RESET, UPSTREAM_IRQS = 0x70000c, 0x705004
SLOT, SLOT_WORDS = 0x7050c0, range(0x7050e4, 0x7050f4, 4)


def records(path):
    text = open(path, encoding='ascii').read()
    lines = [l.split('#')[0].split() for l in text.splitlines()]
    lines = [l for l in lines if l]
    want = int(re.search(r'records=(\d+)', text)[1])
    if len(lines) != want:
        sys.exit(f'{path}: {len(lines)} records, the header says {want}')
    for l in lines:
        if l[0] == 'REG':   # gpon_init.txt has one part only
            l.insert(0, 'start')
        yield l[0], l[1], dict(f.split('=', 1) for f in l[2:])


def convert(part, kind, f):
    def num(name):
        return int(f[name], 16)
    if kind == 'REG' and num('off') < 0xf10000 and num('off') % 4 == 0:
        return REG, num('off'), num('val')
    if kind == 'SOC' and 0xb8000000 <= num('off') < 0xb8004000:
        return SOC, num('off') - 0xb8000000, num('val')
    if part not in PON and kind == 'TABLE' and f['table'] == '23' and f['n'] == '1':
        return VLAN_ROW, num('idx'), num('words')
    if part not in PON and kind == 'CALL' and f['fill'] == 'vlan_members':
        return VLAN_FILL, num('first'), int(f['count'])
    if part not in PON and kind == 'CALL' and f['fill'] in ('cf_rules', 'cf_rules_actions'):
        if num('first') != 0 or f['count'] != '256':
            sys.exit(f'{part}: a fill of {f} is not known')
        return CLS_FILL, int(f['fill'] == 'cf_rules_actions'), num('words')
    sys.exit(f'{part}: a record {kind} {f} is not known')


def start_steps(rows):
    """The start of the MAC, from its recorded writes."""
    out, slot, reset, serials = [], 0, False, 0
    for kind, where, value in rows:
        if where == SLOT:
            slot = value >> 8
        if where == MAC_RESET:
            if reset and not value & 1:
                kind = RESET_END
            reset = value & 1
        # The capture sends a number of its own first. No other number than that of the
        # unit may ever be in this slot.
        if slot == 6 and where in SLOT_WORDS:
            kind, value = SERIAL, SLOT_WORDS.index(where)
            serials += 1
        out.append((kind, where, value))
        if (where, value) == (UPSTREAM_IRQS, 0xa4):
            break   # what comes after it is the service of the first messages
    else:
        sys.exit('gpon_init: the end of the start is not there')
    if serials != 8 or [k for k, _, _ in out].count(RESET_END) != 1:
        sys.exit('gpon_init: the serial number or the reset is not where it was')
    return out


def write(out, tables):
    with open(out, 'w', encoding='ascii') as o:
        o.write('/* Made by tools/switch-table.py from kernel/tables. Its notices apply. */\n')
        for name, rows in tables:
            if name:
                o.write(f'static const struct step {name}[] = {{\n')
            for kind, where, value in rows:
                o.write(f'{{ {kind << 28 | where:#010x}, {value:#010x} }},\n')
            if name:
                o.write('};\n')
            print(f'{name or "switch"}: {len(rows)} steps')


def main():
    tables, out = sys.argv[1:]
    switch, module, mac = [], [], []
    for name in 'board', 'sdkinit':
        for part, kind, f in records(f'{tables}/{name}.txt'):
            row = convert(part, kind, f)
            if part not in PON:
                switch.append(row)
            elif part in ('gpon', 'rxsd'):
                mac.append(row)
            elif row[1] in I2C_SETUP:   # the rest are reads of the module without a wait
                module.append(row)
    start = start_steps([convert('gpon', k, f) for _, k, f in records(f'{tables}/gpon_init.txt')])
    write(f'{out}/switch_table.inc', [('', switch)])
    write(f'{out}/gpon_table.inc',
          [('module_steps', module), ('mac_steps', mac), ('start_steps', start)])


if __name__ == '__main__':
    main()
