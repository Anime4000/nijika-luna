// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * What the OLT set up by OMCI, ITU-T G.988: VLAN Status and QoS Mapper. topology.js has the drawing
 * of the entities. The lanes from the OLT over the SFP to the host follow the Connection page of
 * Peter-PON and the Service page of rtl9601-nijika-ui, and are written new.
 *
 * An entity of /api/mib is [class, id, [attributes], [[attribute, row], ...]]. The numbers:
 *   262 T-CONT    268 GEM port      266, 281 GEM interworking point    130 802.1p mapper
 *   47 bridge port  45 bridge       84 VLAN filter    171 VLAN rules   277 queue
 *   11 PPTP (a LAN port)            329 VEIP (the virtual port of an HGU)
 */
import { notice } from './download.js';
import { api, card, el, head, note, rows, showState } from './app.js';
import { time } from './status.js';

const NONE = 0xffff;
export const hex4 = n => '0x' + n.toString(16).padStart(4, '0');
const chips = (list, c) => list.map(t => el('span', { class: 'chip ' + (c || '') }, t));

/* ---- the entities, with what this page needs of them */
export class Mib {
  constructor(entities) {
    this.all = new Map();
    for (const [c, id, attrs, table, set] of entities) {
      if (!this.all.has(c)) this.all.set(c, new Map());
      this.all.get(c).set(id, { id, attrs, table, set });
    }
  }
  of(c) { return [...(this.all.get(c)?.values() || [])]; }
  get(c, id) { return this.all.get(c)?.get(id); }
  filter(port) { return filterVlans(this, port); }
  rules(type, ptr) { return vlanRules(this, type, ptr); }
  /* The OLT wrote it. Else it is a value of this ONU */
  static byOlt(e, attr) { return !!(e.set & 0x8000 >> attr - 1); }
  static num(e, attr) { return e ? parseInt(e.attrs[attr - 1] || '0', 16) : 0; }
}
const num = Mib.num;

export function filterVlans(mib, port) {
  const f = mib.get(84, port), n = num(f, 3), list = [];
  for (let i = 0; f && i < Math.min(n, 12); i++) list.push(parseInt(f.attrs[0].slice(4 * i, 4 * i + 4), 16) & 0xfff);
  return list;
}

/* The way from a port of a bridge to the fibre: its GEM ports, each with the priorities that use it */
export function gemsOf(mib, port) {
  const type = num(port, 3), to = num(port, 4), out = [];
  const add = (iw, pbits, c) => {
    const w = mib.get(c, iw), g = w && mib.get(268, num(w, 1));
    if (g) out.push({ iw: w, gem: g, pbits, multicast: c === 281 });
  };
  if (type === 5) add(to, [0, 1, 2, 3, 4, 5, 6, 7], 266);
  if (type === 6) add(to, [0, 1, 2, 3, 4, 5, 6, 7], 281);
  const m = type === 3 && mib.get(130, to);
  if (m) {
    const by = new Map();
    for (let p = 0; p < 8; p++) { const iw = num(m, 2 + p); if (iw !== NONE) by.set(iw, [...(by.get(iw) || []), p]); }
    for (const [iw, pbits] of by) add(iw, pbits, 266);
  }
  return out;
}

const isUni = p => num(p, 3) === 1 || num(p, 3) === 11;
const uniName = p => num(p, 3) === 1 ? 'PPTP' : 'VEIP';
export function span(list) {   /* 0,1,2,5 -> 0-2, 5 */
  const out = [];
  for (const n of list) { const l = out.at(-1); if (l && l[1] === n - 1) l[1] = n; else out.push([n, n]); }
  return out.map(([a, b]) => a === b ? a : `${a}-${b}`).join(', ');
}

/* ---- the rules of a UNI, class 171, G.988 9.3.13. Upstream: the filter is the frame of the host */
const ETHER = { 1: 'IPoE', 2: 'PPPoE', 3: 'ARP', 4: 'IPv6 IPoE', 5: 'EAPOL' };
export function vlanRules(mib, type, ptr) {
  const out = new Map();
  for (const e of mib.of(171)) {
    const at = num(e, 1), to = num(e, 7);
    if (!(to === ptr && at === (type === 1 ? 2 : 10))) continue;
    for (const [attr, row] of e.table) {
      if (attr !== 6 || row.length !== 32) continue;
      const r = decode([0, 8, 16, 24].map(k => parseInt(row.slice(k, k + 8), 16) >>> 0)), old = out.get(r.match);
      /* The OLT can write a default beside the one of the ONU, for the same frames: its Drop counts */
      if (!old || r.action === 'Discard') out.set(r.match, r);
    }
  }
  return [...out.values()].sort((a, b) => a.fallback - b.fallback);
}

function decode([w0, w1, w2, w3]) {
  const f = w => ({ pri: w >>> 28, vid: w >>> 15 & 0x1fff }), t = w => ({ pri: w >>> 16 & 15, vid: w >>> 3 & 0x1fff });
  const fo = f(w0), fi = f(w1), to = t(w2), ti = t(w3), remove = w2 >>> 30, eth = ETHER[w1 & 15];
  const id = v => v < 4096 ? `VLAN ${v}` : 'VLAN any', add = [to, ti].filter(x => x.pri !== 15);
  const kind = fo.pri !== 15 ? 'Double tagged' : fi.pri === 15 ? 'Untagged' : 'Tagged', fallback = (kind === 'Tagged' && fi.pri === 14) || (kind === 'Double tagged' && fo.pri === 14);
  const pri = kind === 'Tagged' && fi.pri < 8 ? `, P-bit ${fi.pri}` : '';
  const match = kind + (kind === 'Untagged' ? '' : fallback ? ': any other' : kind === 'Tagged' ? `: ${id(fi.vid)}` : `: ${id(fo.vid)}, ${id(fi.vid)}`) + pri + (eth ? `, ${eth}` : '');
  const host = kind === 'Untagged' ? 'untagged' : fi.vid < 4096 ? fi.vid : null;
  const vid = add.length ? add.at(-1).vid : null, net = add.length ? (vid < 4096 ? vid : host) : remove ? 'untagged' : host;
  const action = remove === 3 ? 'Discard' : !add.length && !remove ? 'Transparent' : !add.length ? 'Remove tag' : net === host ? 'Transparent' : kind === 'Untagged' ? 'Add tag' : 'Translate';
  const say = action === 'Discard' ? 'Discard' : action === 'Transparent' ? 'Transparent' : action === 'Remove tag' ? 'Remove tag' : `${action}: VLAN ${net}` + (add.at(-1).pri < 8 ? `, P-bit ${add.at(-1).pri}` : '');
  return { match, action, host, net, fallback, text: `${match} \u2192 ${say}` };
}

/* ---- VLAN Status */
const bits = n => [0, 1, 2, 3, 4, 5, 6, 7].filter(b => n >> b & 1);
const VENDOR = { ALCL: 'Nokia (ALCL)', HWTC: 'Huawei (HWTC)', ZTEG: 'ZTE (ZTEG)', FHTT: 'FiberHome (FHTT)' };
const RATE = { 1: 1000, 3: 1000, 4: 2500, 6: 2500, 7: 1000 };
export const vendor = v => VENDOR[v] || v || '-';
/* The private classes that the ONT reports: each one below 65280, and the range of those above */
export function privateMe(p) {
  if (!p) return null;
  const low = p.classes.filter(c => c < 65280), high = p.classes.filter(c => c >= 65280);
  const text = [low.length ? span(low) : null, high.length > 1 ? `${high[0]}-${high.at(-1)}` : high[0]].filter(Boolean).join(', ');
  return !p.enabled ? 'Disabled' : text ? `${vendor(p.vendor)}: ${text}` : 'None';
}

/* A rule of the switch as omcid prints it: up tag yes vid 500 pri -1 keep flow 3 */
export function ruleText(r) {
  const m = r.match(/^(up|down) tag (no|yes|any) vid (-?\d+) pri (-?\d+)(?: type ([0-9a-f]+))? (keep|remove|discard|set (-?\d+)\/(-?\d+))(?: flow (\d+))?/);
  if (!m) return null;
  const vid = +m[3] >= 0 && +m[3] < 4095 ? `VLAN ${m[3]}` : m[2] === 'no' ? 'untagged' : m[2] === 'yes' ? 'other tagged' : 'any';
  const what = m[6] === 'keep' ? 'forward' : m[6] === 'remove' ? 'remove tag, forward' : m[6] === 'discard' ? 'drop' :
    `set VLAN ${m[7]}` + (+m[8] >= 0 && +m[8] < 8 ? `, P-bit ${m[8]}` : '');
  return { up: m[1] === 'up', match: vid + (+m[4] >= 0 ? `, P-bit ${m[4]}` : '') + (m[5] ? `, type 0x${m[5]}` : ''), what, flow: m[9] === undefined ? null : +m[9] };
}

/* One lane for each VLAN and UNI. state: active, halfbridge, or standby: the switch uses the other UNI */
export function lanesOf(j, mib) {
  const used = new Set(j.rules.map(ruleText).filter(r => r?.up && r.flow != null).map(r => j.up_gems[r.flow]));
  /* What the switch forwards counts: omcid lets a VLAN of the filter pass a default that discards */
  const passed = new Set(j.rules.filter(r => r.startsWith('up tag yes')).map(r => { const vid = +r.split(' ')[4], flow = ruleText(r)?.flow; return flow == null ? '' : `${vid} ${j.up_gems[flow]}`; }));
  const half = j.half_bridge_vlan, halfGem = j.cpu_flow == null ? null : j.up_gems[j.cpu_flow], out = [];
  for (const v of j.vlans) {
    const by = new Map();
    for (const w of v.ways) {
      if (!w.gems.length) continue;
      const k = `${w.uni} ${hex4(w.uni_id)}` + (w.uni === 'PPTP' ? ` LAN${w.uni_id & 255}` : ''), l = by.get(k) || { vid: v.vid, uni: w.uni, id: w.uni_id, name: k, up: [], down: [] };
      w.gems.forEach(g => (g.down_only ? l.down : l.up).push(g));
      by.set(k, l);
    }
    for (const l of by.values()) {
      const rules = vlanRules(mib, l.uni === 'PPTP' ? 1 : 11, l.id), r = rules.find(x => !x.fallback && x.net === l.vid && x.action !== 'Discard');
      const rest = rules.find(x => x.fallback && x.match.startsWith('Tagged'));
      l.host = r ? r.host : l.vid;
      l.action = r ? r.action : !rules.length || (rest && rest.action !== 'Discard') || l.up.some(g => passed.has(`${l.vid} ${g.gem}`)) ? 'Transparent' : 'Discard';
      l.state = l.vid === half ? (l.up.some(g => g.gem === halfGem) ? 'halfbridge' : 'standby') : l.action === 'Discard' ? 'discard' : l.up.some(g => used.has(g.gem)) ? 'active' : 'standby';
      out.push(l);
    }
  }
  return out;
}

const icon = d => { const e = s('svg', { viewBox: '0 0 24 24', 'aria-hidden': 'true' }); e.append(...d.map(x => s('path', { d: x }))); return e; };
const ICONS = { olt: ['M4 21V5l8-3v19M12 8l8 2v11M2 21h20M7 8v.01M7 12v.01M7 16v.01M16 13v.01M16 17v.01'], sfp: ['M3 8h13l5 2v4l-5 2H3zM6 12h6'], host: ['M3 14h18v6H3zM7 17v.01M11 17v.01M8 14l-2-8M16 14l2-8'] };

function lane(l, j, st, n) {
  const half = l.state === 'halfbridge', b = st.half_bridge, ac = j.scan.results.find(r => r.vid === l.vid && r.answer === 'server');
  const pill = (c, main, sub) => el('span', { class: 'nj-pill ' + c }, el('span', { class: 'nj-pill-main' }, main), el('span', { class: 'nj-pill-sub' }, sub));
  const mark = { active: ['Active', 'good'], halfbridge: ['PPPoE Half-Bridge', 'on'], standby: ['Not in use', ''], discard: ['Discard', ''] }[l.state];
  const tag = v => v === 'untagged' ? 'Untagged' : v == null ? 'VLAN any' : `VLAN ${v}`;
  return el('div', { class: `nj-lane c${n % 4} ` + ({ standby: 'off', discard: 'off drop', halfbridge: 'half' }[l.state] || '') },
    el('p', { class: 'nj-lane-title' }, el('i', { class: 'nj-lane-dot' }), `VLAN ${l.vid}`, el('span', { class: 'nj-lane-uni' }, l.name), el('span', { class: 'chip ' + mark[1] }, mark[0]),
      ac && el('span', { class: 'nj-lane-uni' }, `PPPoE AC: ${ac.name || '-'}`)),
    el('div', { class: 'nj-lane-track' },
      pill('', `VLAN ${l.vid}`, [...l.up.map(g => `GEM ${g.gem} / Alloc-ID ${g.alloc ?? '-'}` + (g.pbits !== 255 ? ` / P-bit ${span(bits(g.pbits))}` : '')), ...l.down.map(g => `DS GEM ${g.gem}`)].join(', ')),
      half ? pill('mid', 'PPPoE terminated', b.up ? `MTU ${b.mtu}, ${b.hardware ? 'Hardware' : 'CPU'} forwarding` : 'Disconnected') : pill('mid', l.action, l.name),
      half ? pill('', 'Untagged', b.up ? `IPoE, DHCP ${b.address}` : 'IPoE, DHCP') : pill('', l.state === 'discard' ? '-' : tag(l.host), l.state === 'standby' ? 'Not in use' : 'Host')));
}

export async function vlans(page) {
  const box = el('div'), sent = el('div');
  let wait;
  const read = async () => {
    const [j, m, st] = await Promise.all([api('vlans'), api('mib'), api('status'), notice().then(n => sent.replaceChildren(...[n].filter(Boolean)))]), scan = j.scan, mib = new Mib(m.entities);
    showState(st);
    const lanes = lanesOf(j, mib), rate = st.host.link ? RATE[st.host.mode] : null;
    const light = st.pon.rx_dbm == null ? 'LOS' : `${st.pon.rx_dbm.toFixed(1)} dBm`, speed = rate ? `${rate} Mbit/s` : 'Link down';
    const node = (k, name, sub) => el('span', { class: 'nj-end-node' }, el('span', { class: 'nj-end-icon' }, icon(ICONS[k])), el('strong', {}, name), el('span', {}, sub));
    const up5 = st.pon.state === 'O5', tx = up5 && st.pon.tx_dbm != null ? `${st.pon.tx_dbm.toFixed(1)} dBm` : null;
    const wire = (ok, below, above) => el('span', { class: 'wire ' + (ok ? 'good' : 'bad') }, above && el('span', { class: 'above', title: 'Tx Power, upstream' }, above), el('span', { class: 'below' }, below));
    const fibre = () => wire(up5, st.pon.rx_dbm == null ? light : `${light} \u25b6`, tx && `\u25c0 ${tx}`);
    /* What the host gets: the VLAN IDs with a tag, and the Half-Bridge without one */
    const inUse = lanes.filter(l => l.state === 'active' || l.state === 'halfbridge');
    const hostSide = [...new Set(inUse.map(l => l.state === 'halfbridge' ? 'IPoE' : l.host === 'untagged' ? 'Untagged' : l.host ?? 'Any'))].sort((a, b) => (typeof a === 'string') - (typeof b === 'string') || a - b).join(', ');
    const ends = el('div', { class: 'nj-lane-track nj-ends' }, node('olt', 'OLT', vendor(j.olt)), node('sfp', 'SFP', st.device.ont || '-'), node('host', 'Host', hostSide || '-'),
      el('span', { class: 'nj-wires' }, fibre(), wire(rate, speed)));
    const go = el('button', { disabled: scan.running || !j.scan_vlans.length, onclick: async () => {
      try { await api('scan', {}); note('scan'); wait = setTimeout(read, 1500); go.disabled = true; } catch (e) { note('scan', e.message, 'bad'); }
    } }, scan.running ? 'Discovery running' : 'PPPoE Discovery');
    const found = v => { const r = scan.results.filter(x => x.vid === v); return !r.length ? '-' : r[0].answer === 'server' ? r.map(x => x.name || 'AC-Name empty').join(', ') : r[0].answer === 'none' ? 'No PADO' : 'Not available'; };
    const rules = j.rules.map(ruleText).filter(Boolean);
    const table = (title, up) => card(title, el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, el('th', {}, 'Match'), el('th', {}, 'Action')),
      rules.filter(r => r.up === up).map(r => el('tr', {}, el('td', {}, r.match), el('td', {}, r.what))))));
    box.replaceChildren(...[
      el('section', { class: 'card lanes' }, ends, el('p', { class: 'chain' }, el('strong', {}, 'OLT'), el('span', { class: up5 ? 'good' : 'bad' }, tx && ['\u25c0 ', tx, el('br')], light, st.pon.rx_dbm != null && ' \u25b6'), el('strong', {}, 'SFP'), el('span', { class: rate ? 'good' : 'bad' }, speed), el('strong', {}, 'Host')), lanes.length ? lanes.map((l, i) => lane(l, j, st, i)) :
        el('p', {}, j.all_pass ? 'No VLAN configured by OLT. All VLANs are forwarded.' : j.have ? 'No VLAN configured by OLT.' : 'No OMCI data. ONU state O5 required.')),
      card('PPPoE Discovery', j.scan_vlans.length ? el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, el('th', {}, 'VLAN ID'), el('th', {}, 'AC-Name')), j.scan_vlans.map(v => el('tr', {}, el('td', {}, v), el('td', {}, found(v)))))) : null,
        el('p', {}, go, ' ', el('span', { class: 'mute' }, scan.seconds_ago != null && scan.results.length ? `Last run: ${time(scan.seconds_ago)} ago.` : 'Sends PADI on each VLAN. The active session is not affected.'))),
      rules.length ? el('div', { class: 'cards' }, table('Upstream VLAN Rules', true), table('Downstream VLAN Rules', false)) : null].filter(Boolean));
    if (scan.running) wait = setTimeout(read, 1500);
  };
  page.append(...head('VLAN Status', 'This page shows the VLAN configuration provisioned by the OLT and the path of each VLAN. PPTP and VEIP are both mapped to the LAN port.'), sent, box);
  await read();
  return () => { clearTimeout(wait); note('scan'); };
}

/* ---- drawing */
const SVG = 'http://www.w3.org/2000/svg';
function s(tag, attrs, ...kids) {
  const e = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attrs || {})) if (v != null) e.setAttribute(k, v);
  e.append(...kids.flat().filter(k => k != null && k !== false));
  return e;
}
const cut = (t, n) => t.length > n ? t.slice(0, n - 1) + '\u2026' : t;

/* nodes: {key, x, y, w, h, title, sub, chip, olt, idle, lost}   links: [from, to]
 * A click shows the whole way of a box, to the left and to the right of it. */
function map(nodes, links, heads, width, height, label) {
  const at = new Map(nodes.map(n => [n.key, n])), parts = new Map();
  const lines = links.filter(([a, b]) => at.has(a) && at.has(b)).map(([a, b]) => {
    const p = at.get(a), q = at.get(b);
    const y = (n, m) => n.tall ? Math.min(Math.max(m.y + m.h / 2, n.y + 8), n.y + n.h - 8) : n.y + n.h / 2;
    const x1 = p.x + p.w, x2 = q.x, y1 = y(p, q), y2 = y(q, p), c = (x2 - x1) / 2;
    const e = s('path', { class: 'link', d: `M${x1} ${y1}C${x1 + c} ${y1} ${x2 - c} ${y2} ${x2} ${y2}` });
    return { a, b, e };
  });
  const svg = s('svg', { class: 'map', viewBox: `0 0 ${width} ${height}`, width, height, role: 'group', 'aria-label': label });
  const reach = (key, from, to) => {
    const seen = new Set([key]), next = [key];
    while (next.length) { const k = next.pop(); for (const l of lines) if (l[from] === k && !seen.has(l[to])) { seen.add(l[to]); next.push(l[to]); } }
    return seen;
  };
  let traced;
  const trace = key => {
    traced = traced === key ? null : key;
    svg.classList.toggle('traced', !!traced);
    const right = traced && reach(key, 'a', 'b'), left = traced && reach(key, 'b', 'a');
    for (const [k, e] of parts) e.classList.toggle('on', !!traced && (right.has(k) || left.has(k)));
    for (const l of lines) l.e.classList.toggle('on', !!traced && ((right.has(l.a) && right.has(l.b)) || (left.has(l.a) && left.has(l.b))));
  };
  svg.append(...heads.map(([x, t]) => s('text', { class: 'h', x, y: 14 }, t)), ...lines.map(l => l.e));
  for (const n of nodes) {
    const g = s('g', { class: ['node', n.olt && 'olt', n.idle && 'idle', n.lost && 'lost'].filter(Boolean).join(' '), tabindex: 0, role: 'button',
      'aria-label': [n.title, n.sub, n.chip].filter(Boolean).join(', ') },
      s('title', {}, [n.title, n.sub, n.chip].filter(Boolean).join('\n')),
      s('rect', { class: 'box', x: n.x, y: n.y, width: n.w, height: n.h, rx: 7 }), s('rect', { class: 'edge', x: n.x, y: n.y + 6, width: 3, height: n.h - 12, rx: 1.5 }));
    if (n.tall) g.append(s('text', { class: 't', 'text-anchor': 'middle', transform: `translate(${n.x + n.w / 2 + 5} ${n.y + n.h / 2}) rotate(-90)` }, n.title));
    else {
      const room = Math.floor((n.w - 16) / 6.6);
      g.append(s('text', { class: 't', x: n.x + 11, y: n.y + (n.sub ? 18 : n.h / 2 + 4) }, cut(n.title, room)));
      if (n.sub) g.append(s('text', { class: 'm', x: n.x + 11, y: n.y + 33 }, cut(n.sub, room + 2)));
      if (n.chip) g.append(s('rect', { class: 'chipbox', x: n.x + 10, y: n.y + 40, width: n.w - 20, height: 17, rx: 4 }), s('text', { class: 'm', x: n.x + 16, y: n.y + 52 }, cut(n.chip, room)));
    }
    g.addEventListener('click', () => trace(n.key));
    g.addEventListener('keydown', ev => { if (ev.key === 'Enter' || ev.key === ' ') { ev.preventDefault(); trace(n.key); } });
    parts.set(n.key, g);
    svg.append(g);
  }
  return svg;
}

const POLICY = ['Null', 'SP', 'WRR'];

async function readMib() {
  const j = await api('mib');
  return j.entities.length ? new Mib(j.entities) : null;
}
const nothing = () => card(null, el('p', {}, 'No OMCI data. ONU state O5 required.'));

export async function topology(page) {
  page.append(...head('OMCI Topology', 'This page shows the OMCI managed entities and their relations, ANI side to UNI side.'));
  return (await import('./topology.js')).show(page);
}

/* The ONU numbers its queues with a priority of its own. It is a wish of the OLT only when the OLT wrote it */
const queueOf = q => q && { id: q.id, priority: num(q, 6) & 0xffff, weight: num(q, 8), own: !Mib.byOlt(q, 6) };
const priorityOf = q => `Priority ${q.priority}` + (q.own ? ' (ONU default)' : '');

/* ---- QoS Mapper: which priority goes to which GEM port, queue and T-CONT */
export function qosOf(mib, port) {
  const gems = gemsOf(mib, port), mapper = num(port, 3) === 3 ? mib.get(130, num(port, 4)) : null;
  return { mapper, gems: gems.map(({ gem: g, pbits, multicast }) => {
    const up = num(g, 3) !== 2, q = up ? mib.get(277, num(g, 4)) : null, t = up ? mib.get(262, num(g, 2)) : null, down = mib.get(277, num(g, 7));
    return { gem: num(g, 1), pbits, multicast, up, queue: queueOf(q),
      tcont: t && { id: t.id, alloc: num(t, 1), policy: num(t, 3) }, down: queueOf(down) };
  }) };
}

/* Attribute 10 of the mapper: 0 the DSCP of an untagged frame gives its priority, 1 a fixed one */
export function untagged(mapper) {
  if (!mapper) return null;
  if (num(mapper, 10) === 1) return { fixed: num(mapper, 12) };
  const map = mapper.attrs[10] || '', all = [];
  for (let i = 0; i + 6 <= map.length; i += 6) { const v = parseInt(map.slice(i, i + 6), 16); for (let k = 7; k >= 0; k--) all.push(v >> 3 * k & 7); }
  return { dscp: all };
}

function qosMap(q) {
  const W = 176, H = 44, X = [0, 130, 372, 614], nodes = [], links = [];
  for (let p = 0; p < 8; p++) nodes.push({ key: 'p' + p, x: X[0], y: 26 + p * 32, w: 84, h: 26, title: 'P-bit ' + p, idle: !q.gems.some(g => g.up && g.pbits.includes(p)) });
  const n = q.gems.filter(g => g.up), step = Math.max(56, 252 / Math.max(1, n.length));
  n.forEach((g, i) => {
    const y = 26 + i * step + (step - H) / 2;
    nodes.push({ key: 'g' + g.gem, x: X[1], y, w: W, h: H, title: 'GEM ' + g.gem, sub: `P-bit ${span(g.pbits)}`, olt: true });
    g.pbits.forEach(p => links.push(['p' + p, 'g' + g.gem]));
    if (g.queue && !nodes.some(x => x.key === 'q' + g.queue.id)) nodes.push({ key: 'q' + g.queue.id, x: X[2], y, w: W, h: H, title: 'Queue ' + hex4(g.queue.id), sub: priorityOf(g.queue) + (g.queue.own ? '' : `, Weight ${g.queue.weight}`) });
    if (g.tcont && !nodes.some(x => x.key === 't' + g.tcont.id)) nodes.push({ key: 't' + g.tcont.id, x: X[3], y, w: W, h: H, title: 'Alloc-ID ' + g.tcont.alloc, sub: POLICY[g.tcont.policy] || 'T-CONT' });
    if (g.queue) links.push(['g' + g.gem, 'q' + g.queue.id]);
    if (g.tcont) links.push([g.queue ? 'q' + g.queue.id : 'g' + g.gem, 't' + g.tcont.id]);
  });
  return map(nodes, links, [[X[0], '802.1p'], [X[1], 'GEM Port'], [X[2], 'Priority Queue'], [X[3], 'T-CONT']], X[3] + W + 2, Math.max(290, 30 + n.length * step), 'Priorities to queues');
}

export async function qos(page) {
  page.append(...head('QoS Mapper', 'This page shows the upstream QoS mapping provisioned by the OLT: 802.1p, GEM port, priority queue, T-CONT. Read only.'));
  const mib = await readMib();
  const ways = mib ? mib.of(47).filter(p => !isUni(p) && gemsOf(mib, p).some(g => num(g.gem, 3) !== 2)).map(p => {
    const uni = mib.of(47).find(u => isUni(u) && num(u, 1) === num(p, 1)), v = filterVlans(mib, p.id);
    return { p, name: (v.length ? 'VLAN ' + v.join(', ') : 'VLAN any') + (uni ? ' / ' + uniName(uni) : '') };
  }) : [];
  if (!ways.length) { page.append(nothing()); return; }
  const box = el('div'), tabs = el('div', { class: 'tabs' });
  const show = w => {
    tabs.replaceChildren(...ways.map(x => el('button', { 'aria-pressed': String(x === w), onclick: () => show(x) }, x.name)));
    const q = qosOf(mib, w.p), u = untagged(q.mapper);
    const table = el('table', {}, el('tr', {}, ['P-bit', 'GEM Port', 'US Queue', 'T-CONT', 'DS Queue'].map(t => el('th', {}, t))), q.gems.map(g => el('tr', {},
      el('td', {}, chips(g.pbits.map(String), 'on')), el('td', {}, g.gem + (g.multicast ? ' multicast' : '')),
      el('td', {}, g.queue ? `${hex4(g.queue.id)}, ${priorityOf(g.queue)}, Weight ${g.queue.weight}` : '-'),
      el('td', {}, g.tcont ? `Alloc-ID ${g.tcont.alloc}, ${POLICY[g.tcont.policy] || 'Policy ' + g.tcont.policy}` : '-'),
      el('td', {}, g.down ? `${hex4(g.down.id)}, ${priorityOf(g.down)}` : '-'))));
    let dscp = null;
    if (u && 'fixed' in u) dscp = el('p', {}, `Untagged frame default P-bit: ${u.fixed}`);
    else if (u) {
      const by = [0, 1, 2, 3, 4, 5, 6, 7].map(p => [p, u.dscp.flatMap((v, i) => v === p ? [i] : [])]).filter(([, l]) => l.length);
      dscp = by.length ? [el('p', {}, 'Untagged frame DSCP to P-bit mapping:'), rows(by.map(([p, l]) => [`P-bit ${p}`, 'DSCP ' + span(l)]))] : null;
    }
    box.replaceChildren(card('Upstream Mapping', el('div', { class: 'scroll' }, qosMap(q))), card('Mapping Table', el('div', { class: 'scroll' }, table),
      q.gems.some(g => g.queue?.own || g.down?.own) && el('p', {}, 'ONU default: queue priority not provisioned by the OLT. Not related to the P-bit.'), dscp));
  };
  page.append(tabs, box);
  show(ways[0]);
}
