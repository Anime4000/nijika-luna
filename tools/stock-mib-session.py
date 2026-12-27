#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""The output of tools/stock-mib.txt as the messages of an OLT, for test/omcid.py and the preview.

    tools/stock-mib-session.py <PuTTY log> <text for the head of the file> > test/fixtures/omci-<name>.txt

A MIB tells the result and not the messages: the order is made up, first what others point to. Only
the classes of the service are used, so nothing of the unit or the user gets into the file."""
import re
import sys

RESET, CREATE, SET = 0x4f, 0x44, 0x48
# class: attributes that a Create has, in their order, with their size. G.988
CLASSES = {
    272: [('MaxGemPayloadSize', 2)],
    45: [('SpanTreeInd', 1), ('LearningInd', 1), ('AtmBriInd', 1), ('Priority', 2), ('MaxAge', 2), ('HelloTime', 2), ('ForwardDelay', 2), ('DiscardUnknow', 1),
         ('MacLearningDepth', 1), ('DynamicFilteringAgeingTime', 4)],
    268: [('PortID', 2), ('TcAdapterPtr', 2), ('Direction', 1), ('UsTraffMgmtPtr', 2), ('UsTraffDescPtr', 2), ('DsPriQPtr', 2), ('DsTraffDescPtr', 2), ('EncryptionKeyRing', 1)],
    266: [('GemCtpPtr', 2), ('IwOpt', 1), ('ServProPtr', 2), ('IwTpPtr', 2), ('GalProfPtr', 2)],
    47: [('BridgeIdPtr', 2), ('PortNum', 1), ('TPType', 1), ('TPPointer', 2), ('PortPriority', 2), ('PortPathCost', 2), ('PortSpanTreeInd', 1), ('EncapMethod', 1),
         ('LanFCSInd', 1), ('NumOfAllowedMac', 1)],
    78: [('UsTagOpMode', 1), ('UsTagTci', 2), ('DsTagOpMode', 1), ('Type', 1), ('Pointer', 2)],
}


def number(text):
    return int(text, 16) if text.lower().startswith('0x') else int(text)


def entities(text):
    """class -> [(instance, {name: value}, [(PRI, VID) of a filter])]"""
    out, cls = {}, None
    for line in text.replace('\r', '').split('\n'):
        if m := re.match(r'=== ME (\d+) ===$', line):
            cls = int(m[1])
        elif cls and (m := re.match(r'Entity[Ii][dD]: (0x[0-9a-fA-F]+)', line)):
            out.setdefault(cls, []).append((int(m[1], 16), {}, []))
        elif cls and out.get(cls):
            if m := re.match(r'FilterTbl\[\d+\]: PRI (\d+),CFI (\d+), VID (\d+)', line):
                out[cls][-1][2].append(int(m[1]) << 13 | int(m[2]) << 12 | int(m[3]))
            elif m := re.match(r'(\w+): +(0x[0-9a-fA-F]+|\d+)$', line):
                out[cls][-1][1].setdefault(m[1], number(m[2]))
    return out


def main():
    with open(sys.argv[1], encoding='latin1') as f:
        mib = entities(f.read())
    lines, count = [], 0

    def message(kind, cls, me, body=b''):
        nonlocal count
        count += 1
        lines.append((count.to_bytes(2, 'big') + bytes([kind, 0x0a]) + cls.to_bytes(2, 'big') + me.to_bytes(2, 'big') + body).ljust(40, b'\0')[:40].hex())

    message(RESET, 2, 0)
    for me, v, _ in mib.get(262, []):
        if v.get('AllocID', 0xff) not in (0xff, 0xffff):
            message(SET, 262, me, b'\x80\0' + v['AllocID'].to_bytes(2, 'big'))
    for cls, attrs in CLASSES.items():
        for me, v, _ in mib.get(cls, []):
            message(CREATE, cls, me, b''.join((v.get(name, 0) & (1 << 8 * size) - 1).to_bytes(size, 'big') for name, size in attrs))
    for me, v, tags in mib.get(84, []):
        message(CREATE, 84, me, b''.join(t.to_bytes(2, 'big') for t in tags).ljust(24, b'\0') + bytes([v['FwdOp'], v['NumOfEntries']]))
    for cls in (130, 171):
        if mib.get(cls):
            sys.exit(f'class {cls}: not written yet, no capture had it')
    print('# ' + sys.argv[2] + '\n# Made by tools/stock-mib-session.py: the MIB is that of the line, the messages and their order are made up.')
    print('\n'.join(lines))


if __name__ == '__main__':
    main()
