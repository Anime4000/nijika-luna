// SPDX-License-Identifier: GPL-2.0-only
/*
 * What the OLT set up by OMCI, ITU-T G.988: VLAN Status, OMCI Topology, QoS Mapper.
 *
 * An entity of /api/mib is [class, id, [attributes], [[attribute, row], ...]]. The numbers:
 *   262 T-CONT    268 GEM port      266, 281 GEM interworking point    130 802.1p mapper
 *   47 bridge port  45 bridge       84 VLAN filter    171 VLAN rules   277 queue
 *   11 PPTP (a LAN port)            329 VEIP (the virtual port of an HGU)
 */
import { api, card, el, head, note, rows } from './app.js';
import { time } from './status.js';

const NONE = 0xffff;
const hex4 = n => '0x' + n.toString(16).padStart(4, '0');
const chips = (list, c) => list.map(t => el('span', { class: 'chip ' + (c || '') }, t));

/* ---- the entities, with what this page needs of them */
export class Mib {
  constructor(entities) {
    this.all = new Map();
    for (const [c, id, attrs, table] of entities) {
      if (!this.all.has(c)) this.all.set(c, new Map());
      this.all.get(c).set(id, { id, attrs, table });
    }
  }
  of(c) { return [...(this.all.get(c)?.values() || [])]; }
  get(c, id) { return this.all.get(c)?.get(id); }
  static num(e, attr) { return e ? parseInt(e.attrs[attr - 1] || '0', 16) : 0; }
}
const num = Mib.num;

function filterVlans(mib, port) {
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

/* ---- VLAN Status */
const bits = n => [0, 1, 2, 3, 4, 5, 6, 7].filter(b => n >> b & 1);

/* A rule of the switch as omcid prints it: up tag yes vid 500 pri -1 keep flow 3 */
export function ruleText(r) {
  const m = r.match(/^(up|down) tag (no|yes|any) vid (-?\d+) pri (-?\d+)(?: type ([0-9a-f]+))? (keep|remove|discard|set (-?\d+)\/(-?\d+))/);
  if (!m) return null;
  const vid = +m[3] >= 0 && +m[3] < 4095 ? `VLAN ${m[3]}` : m[2] === 'no' ? 'untagged' : m[2] === 'yes' ? 'other tagged' : 'any';
  const what = m[6] === 'keep' ? 'forward' : m[6] === 'remove' ? 'remove tag, forward' : m[6] === 'discard' ? 'drop' :
    `set VLAN ${m[7]}` + (+m[8] >= 0 && +m[8] < 8 ? `, priority ${m[8]}` : '');
  return { up: m[1] === 'up', match: vid + (+m[4] >= 0 ? `, priority ${m[4]}` : '') + (m[5] ? `, type 0x${m[5]}` : ''), what };
}

function scanCell(v, scan) {
  const r = scan.results.filter(x => x.vid === v.vid);
  if (!r.length) return el('span', { class: 'mute' }, '-');
  if (r[0].answer !== 'server') return el('span', { class: 'mute' }, r[0].answer === 'none' ? 'No PADO' : 'Not available');
  return r.map(x => el('div', { class: 'good' }, x.name || 'AC-Name empty'));
}

export async function vlans(page) {
  const box = el('div');
  let wait;
  const read = async () => {
    const j = await api('vlans'), scan = j.scan;
    const list = j.vlans.map(v => {
      const unis = [...new Set(v.ways.map(w => w.uni))].sort();
      const gems = new Map();
      v.ways.forEach(w => w.gems.forEach(g => gems.set(`${w.uni} ${g.gem}`, { ...g, uni: w.uni })));
      return el('tr', {}, el('td', {}, el('strong', {}, v.vid), v.vid === j.half_bridge_vlan && [' ', ...chips(['Half-Bridge'], 'on')]),
        el('td', {}, unis.length ? chips(unis, 'good') : el('span', { class: 'mute' }, '-')),
        el('td', {}, [...gems.values()].map(g => el('div', {}, `${g.uni}: GEM ${g.gem}` + (g.down_only ? ', downstream only' : `, Alloc-ID ${g.alloc ?? '-'}`) +
          (g.pbits !== 255 ? `, P-bit ${span(bits(g.pbits))}` : '')))),
        el('td', {}, scanCell(v, scan)));
    });
    const go = el('button', { disabled: scan.running || !!scan.refused || !j.vlans.length, onclick: async () => {
      try { await api('scan', {}); note('scan'); wait = setTimeout(read, 1500); go.disabled = true; } catch (e) { note('scan', e.message, 'bad'); }
    } }, scan.running ? 'Discovery running' : 'PPPoE Discovery');
    const rules = j.rules.map(ruleText).filter(Boolean);
    const table = (title, up) => el('div', { class: 'card' }, el('h2', {}, title), el('div', { class: 'scroll' }, el('table', {},
      el('tr', {}, el('th', {}, 'Match'), el('th', {}, 'Action')),
      rules.filter(r => r.up === up).map(r => el('tr', {}, el('td', {}, r.match), el('td', {}, r.what))))));
    box.replaceChildren(...[card(null, j.vlans.length ? el('div', { class: 'scroll' }, el('table', {},
      el('tr', {}, ['VLAN ID', 'UNI', 'GEM Port / Alloc-ID', 'PPPoE AC'].map(t => el('th', {}, t))), list)) :
      el('p', {}, j.have ? 'No VLAN configured by OLT.' : 'No OMCI data. ONU state O5 required.'),
      el('p', {}, go, ' ', el('span', { class: 'mute' }, scan.refused ? `Not available: ${scan.refused}.` : scan.seconds_ago != null && scan.results.length ? `Last run: ${time(scan.seconds_ago)} ago.` : 'Sends PADI on each VLAN. No session is created.'))),
      j.half_bridge_vlan && el('p', { class: 'mute' }, `VLAN ${j.half_bridge_vlan}: terminated by PPPoE Half-Bridge, not bridged to LAN.`),
      rules.length ? el('div', { class: 'cards' }, table('Upstream VLAN Rules', true), table('Downstream VLAN Rules', false))  : null].filter(Boolean));
    if (scan.running) wait = setTimeout(read, 1500);
  };
  page.append(...head('VLAN Status', 'This page shows the VLAN configuration provisioned by the OLT. PPTP and VEIP are both mapped to the LAN port.'), box);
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

/* ---- OMCI Topology: T-CONT, GEM port, mapper, bridge port, bridge, bridge port, UNI */
export function topologyOf(mib) {
  const X = [0, 166, 332, 498, 664, 710, 876], W = 148, H = 62, STEP = 74, TOP = 26;
  const nodes = [], links = [], have = new Set();
  const put = n => { if (!have.has(n.key)) { have.add(n.key); nodes.push({ w: W, h: H, ...n }); } };
  let y = TOP;
  const used = new Set(), usedGem = new Set();
  const bridges = mib.of(45).map(b => {
    const ports = mib.of(47).filter(p => num(p, 1) === b.id);
    return { b, fibre: ports.filter(p => !isUni(p)), unis: ports.filter(isUni) };
  }).sort((a, b) => !a.fibre.length - !b.fibre.length || a.b.id - b.b.id);
  for (const { b, fibre, unis } of bridges) {
    const top = y, idle = !fibre.length || !unis.length;
    for (const p of fibre) {
      const start = y, gems = gemsOf(mib, p), mapper = num(p, 3) === 3, vl = filterVlans(mib, p.id);
      let fresh = 0;
      for (const { gem: g, multicast } of gems) {
        const gk = 'g' + g.id, t = num(g, 3) !== 2 && mib.get(262, num(g, 2));
        usedGem.add(g.id);
        if (!have.has(gk)) {
          const gy = start + STEP * fresh++;
          put({ key: gk, x: X[1], y: gy, title: 'GEM ' + num(g, 1), sub: num(g, 3) === 2 ? 'DS' : num(g, 3) === 1 ? 'US' : 'US/DS', chip: multicast ? 'multicast' : null, h: multicast ? H : 44, olt: true });
          if (t) {
            used.add(t.id);
            put({ key: 't' + t.id, x: X[0], y: gy, title: 'Alloc-ID ' + num(t, 1), sub: POLICY[num(t, 3)] || 'T-CONT ' + hex4(t.id), h: 44 });
          }
        }
        if (t) links.push(['t' + t.id, gk]);
        links.push([gk, mapper ? 'm' + num(p, 4) : 'p' + p.id]);
      }
      if (mapper) {
        const lost = !mib.get(130, num(p, 4));
        put({ key: 'm' + num(p, 4), x: X[2], y: start, title: hex4(num(p, 4)), sub: lost ? 'missing' : gems.length === 1 ? `P-bit ${span(gems[0].pbits)}` : `${gems.length} GEM ports`, h: 44, olt: true, lost });
        links.push(['m' + num(p, 4), 'p' + p.id]);
      }
      put({ key: 'p' + p.id, x: X[3], y: start, title: hex4(p.id), sub: mapper ? 'mapper' : 'GEM port', chip: vl.length ? 'VLAN ' + vl.join(', ') : 'VLAN any', olt: true, lost: !gems.length });
      links.push(['p' + p.id, 'b' + b.id]);
      y = start + STEP * Math.max(1, fresh);
    }
    let uy = top + Math.max(0, (y - top - STEP * unis.length) / 2);
    for (const p of unis) {
      const u = mib.get(num(p, 3) === 1 ? 11 : 329, num(p, 4)), r = mib.of(171).filter(e => num(e, 7) === num(p, 4)).reduce((n, e) => n + e.table.length, 0);
      put({ key: 'p' + p.id, x: X[5], y: uy, title: hex4(p.id), sub: uniName(p), h: 44, olt: true, idle });
      put({ key: 'u' + p.id, x: X[6], y: uy, title: `${uniName(p)} ${hex4(num(p, 4))}`, sub: num(p, 3) === 1 ? 'Ethernet UNI' : 'Virtual Ethernet', chip: `VLAN rules: ${r}`, idle, lost: !u });
      links.push(['b' + b.id, 'p' + p.id], ['p' + p.id, 'u' + p.id]);
      uy += STEP;
    }
    y = Math.max(y, uy, top + STEP);
    put({ key: 'b' + b.id, x: X[4], y: top, w: 28, h: y - top - (STEP - H), title: hex4(b.id), olt: true, tall: true, idle });
    y += 10;
  }
  const rest = [mib.of(262).filter(t => !used.has(t.id)).length, mib.of(268).filter(g => !usedGem.has(g.id)).length];
  return { nodes, links, heads: [[X[0], 'T-CONT'], [X[1], 'GEM Port'], [X[2], '802.1p Mapper'], [X[3], 'Bridge Port (ANI)'], [X[4] - 8, 'Bridge'], [X[5], 'Bridge Port (UNI)'], [X[6], 'UNI']]
    .map(([x, t]) => [Math.max(0, x), t]).filter(([, t]) => t !== 'Bridge'), width: X[6] + W + 2, height: y, rest };
}

async function readMib() {
  const j = await api('mib');
  return j.entities.length ? new Mib(j.entities) : null;
}
const nothing = () => card(null, el('p', {}, 'No OMCI data. ONU state O5 required.'));

export async function topology(page) {
  page.append(...head('OMCI Topology', 'This page shows the OMCI managed entities and their relations, ANI side to UNI side. Select an entity to trace the path.'));
  const mib = await readMib();
  if (!mib) { page.append(nothing()); return; }
  const t = topologyOf(mib);
  page.append(el('div', { class: 'card' }, el('div', { class: 'scroll' }, map(t.nodes, t.links, t.heads, t.width, t.height, 'OMCI topology')),
    el('p', { class: 'key' }, el('span', {}, el('i', { class: 'olt' }), 'Created by OLT'), el('span', {}, el('i'), 'Created by ONU'), el('span', {}, 'Faded: not in use'), el('span', {}, 'Red: invalid pointer')),
    (t.rest[0] || t.rest[1]) ? el('p', { class: 'mute' }, `Not shown: ${t.rest[0]} T-CONT, ${t.rest[1]} GEM port without bridge.`) : null));
}

/* ---- QoS Mapper: which priority goes to which GEM port, queue and T-CONT */
export function qosOf(mib, port) {
  const gems = gemsOf(mib, port), mapper = num(port, 3) === 3 ? mib.get(130, num(port, 4)) : null;
  return { mapper, gems: gems.map(({ gem: g, pbits, multicast }) => {
    const up = num(g, 3) !== 2, q = up ? mib.get(277, num(g, 4)) : null, t = up ? mib.get(262, num(g, 2)) : null, down = mib.get(277, num(g, 7));
    return { gem: num(g, 1), pbits, multicast, up, queue: q && { id: q.id, priority: num(q, 6) & 0xffff, weight: num(q, 8) },
      tcont: t && { id: t.id, alloc: num(t, 1), policy: num(t, 3) }, down: down && { id: down.id, priority: num(down, 6) & 0xffff, weight: num(down, 8) } };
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
    if (g.queue && !nodes.some(x => x.key === 'q' + g.queue.id)) nodes.push({ key: 'q' + g.queue.id, x: X[2], y, w: W, h: H, title: 'Queue ' + hex4(g.queue.id), sub: `Priority ${g.queue.priority}, Weight ${g.queue.weight}` });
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
      el('td', {}, g.queue ? `${hex4(g.queue.id)}, Priority ${g.queue.priority}, Weight ${g.queue.weight}` : '-'),
      el('td', {}, g.tcont ? `Alloc-ID ${g.tcont.alloc}, ${POLICY[g.tcont.policy] || 'Policy ' + g.tcont.policy}` : '-'),
      el('td', {}, g.down ? `${hex4(g.down.id)}, Priority ${g.down.priority}` : '-'))));
    let dscp = null;
    if (u && 'fixed' in u) dscp = el('p', {}, `Untagged frame default P-bit: ${u.fixed}`);
    else if (u) {
      const by = [0, 1, 2, 3, 4, 5, 6, 7].map(p => [p, u.dscp.flatMap((v, i) => v === p ? [i] : [])]).filter(([, l]) => l.length);
      dscp = by.length ? [el('p', {}, 'Untagged frame DSCP to P-bit mapping:'), rows(by.map(([p, l]) => [`P-bit ${p}`, 'DSCP ' + span(l)]))] : null;
    }
    box.replaceChildren(card('Upstream Mapping', el('div', { class: 'scroll' }, qosMap(q))), card('Mapping Table', el('div', { class: 'scroll' }, table), dscp));
  };
  page.append(tabs, box);
  show(ways[0]);
}
