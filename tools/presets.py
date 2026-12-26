#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Checks presets/ont.tsv and writes it as C data.

    tools/presets.py <ont.tsv> <output.h>
"""
import sys

LENGTH = {'vendor': 4, 'model': 20, 'hwver': 14, 'swver1': 14, 'swver2': 14}
VALUES = {'type': ('sfu', 'hgu'), 'pots': ('0', '1', '2'), 'lan': ('1', '2', '3', '4'),
          'unknown_me': ('0', '1'), 'tm_opt': ('0', '1', '2')}


def main(tsv, out):
    lines = [l.split('\t') for l in open(tsv, encoding='ascii').read().splitlines()
             if l and not l.startswith('#')]
    rows = [dict(zip(lines[0], l, strict=True)) for l in lines[1:]]
    for r in rows:
        for k, n in LENGTH.items():
            if not 0 < len(r[k]) <= n or '"' in r[k] or '\\' in r[k]:
                sys.exit(f"{r['name']}: bad {k}")
        for k, v in VALUES.items():
            if r[k] not in v:
                sys.exit(f"{r['name']}: bad {k}")
        if len(r['vendor']) != 4 or (r['type'] == 'sfu' and r['lan'] != '1'):
            sys.exit(f"{r['name']}: bad vendor or lan")
    for k in ('id', 'name', 'model'):
        if len({r[k] for r in rows}) != len(rows):
            sys.exit(f'{k} is not unique')
    if [r['default'] for r in rows].count('1') != 1:
        sys.exit('one row must be the default')
    rows.sort(key=lambda r: r['default'] != '1')    # the first one is the default
    with open(out, 'w', encoding='ascii') as f:
        f.write('/* made by tools/presets.py from presets/ont.tsv */\n')
        for r in rows:
            f.write('{{ {id}, "{name}", "{vendor}", "{model}", "{hwver}", "{swver1}", "{swver2}", '
                    '{product}, {tm_opt}, {omcc}, {unknown_me}, {pots}, {hgu}, {lan} }},\n'.format(
                        **{**r, 'omcc': r['omcc'] or 128, 'hgu': int(r['type'] == 'hgu')}))


main(*sys.argv[1:])
