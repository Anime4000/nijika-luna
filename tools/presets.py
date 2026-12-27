#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""Checks presets/ont.tsv and presets/vendor-me.tsv and writes them as C data.

    tools/presets.py <ont.tsv> <presets.h> [<vendor-me.tsv> <vendor_me.h>]
"""
import re
import sys

LENGTH = {'vendor': 4, 'model': 20, 'hwver': 14, 'swver1': 14, 'swver2': 14, 'label': 60, 'isp': 60}
VALUES = {'type': ('sfu', 'hgu'), 'pots': ('0', '1', '2'), 'lan': ('1', '2', '3', '4'),
          'tm_opt': ('0', '1', '2')}


def table(tsv):
    lines = [l.split('\t') for l in open(tsv, encoding='ascii').read().splitlines()
             if l and not l.startswith('#')]
    return [dict(zip(lines[0], l, strict=True)) for l in lines[1:]]


def onts(tsv, out):
    rows = table(tsv)
    for r in rows:
        for k, n in LENGTH.items():
            if not (0 < len(r[k]) or k == 'isp') or len(r[k]) > n or '"' in r[k] or '\\' in r[k]:
                sys.exit(f"{r['name']}: bad {k}")
        for k, v in VALUES.items():
            if r[k] not in v:
                sys.exit(f"{r['name']}: bad {k}")
        if len(r['vendor']) != 4 or (r['type'] == 'sfu' and r['lan'] != '1'):
            sys.exit(f"{r['name']}: bad vendor or lan")
        if not 128 <= int(r['omcc']) <= 191 or r['name'] == 'custom':
            sys.exit(f"{r['name']}: bad omcc or name")
    for k in ('id', 'name'):
        if len({r[k] for r in rows}) != len(rows):
            sys.exit(f'{k} is not unique')
    if len({(r['vendor'], r['model'], r['swver1']) for r in rows}) != len(rows):
        sys.exit('the same ONT twice')
    if [r['default'] for r in rows].count('1') != 1:
        sys.exit('one row must be the default')
    rows.sort(key=lambda r: r['default'] != '1')    # the first one is the default
    with open(out, 'w', encoding='ascii') as f:
        f.write('/* made by tools/presets.py from presets/ont.tsv */\n')
        for r in rows:
            f.write('{{ {id}, "{name}", "{vendor}", "{model}", "{hwver}", "{swver1}", "{swver2}", '
                    '{product}, {tm_opt}, {omcc}, {pots}, {hgu}, {lan}, "{label}", "{isp}" }},\n'
                    .format(**{**r, 'hgu': int(r['type'] == 'hgu')}))


def classes(tsv, out):
    rows, seen = table(tsv), set()
    with open(out, 'w', encoding='ascii') as f:
        f.write('/* made by tools/presets.py from presets/vendor-me.tsv */\n')
        for r in rows:
            who = f"{r['vendor']} {r['class']}"
            size = re.findall(r'(\d+)([rwcs])(t?)', r['attributes'])
            if (who in seen or ' '.join(map(''.join, size)) != r['attributes'] or not 0 < len(size) <= 16 or
                    any(not 0 < int(n) <= (32 if t else 25) for n, _, t in size)):
                sys.exit(f'{who}: bad attributes, or twice')
            seen.add(who)
            for v in r['values'].split() if r['values'] != '-' else ():
                m = re.fullmatch(r'(?:(\d+):)?(\d+)=((?:[0-9a-f]{2})+)', v)
                if not m or int(size[int(m[2]) - 1][0]) * 2 != len(m[3]) or size[int(m[2]) - 1][2]:
                    sys.exit(f'{who}: bad value {v}')
            ids = '' if r['instances'] == '-' else r['instances']
            values = '' if r['values'] == '-' else r['values']
            f.write(f'{{ {r["class"]}, BY_{r["by"].upper()}, "Private", "{r["attributes"]}", '
                    f'"{r["vendor"]}", "{ids}", "{values}" }},\n')


onts(*sys.argv[1:3])
if len(sys.argv) > 3:
    classes(*sys.argv[3:])
