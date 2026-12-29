// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Under the Hood, from the PON card of Device Status: the way of a frame through the device, live, and the data of
 * each part. The arrangement follows the PPPoE Half-Bridge drawing of openpon.org (Open PON Foundation), the idea of the
 * page Peter-PON. All of it is drawn here. */
import { api, card, el, every, head, rows, showState } from './app.js';
import { bitrate, forwarding, MODES, rate, STATES, time } from './status.js';
import { vendor } from './service.js';

const SVG = 'http://www.w3.org/2000/svg';
const s = (tag, attrs, ...kids) => {
  const e = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attrs || {})) if (v != null) e.setAttribute(k, v);
  e.append(...kids.flat().filter(k => k != null && k !== false));
  return e;
};
const num = v => v == null ? '-' : v.toLocaleString('en-US').replace(/,/g, ' ');
const dbm = nw => nw > 0 ? 10 * Math.log10(nw / 1e6) : null;
const DRIVER = { '0x6a': 'GN25L95 (0x6a)' };
const PRIORITY = w => w ? `WRR, weight ${w}` : 'SP';

/* ---- the drawing. Each box is a button for its data */
const BOXES = {
  olt: [8, 176, 128, 128, 'OLT'], ploam: [246, 74, 118, 62, 'PLOAM'], omci: [374, 74, 118, 62, 'OMCI'], pppoe: [502, 74, 118, 62, 'PPPoE Client'], dhcp: [630, 74, 118, 62, 'DHCP Server'],
  optics: [214, 190, 92, 100, 'BOSA'], switch: [334, 176, 326, 128, 'Switch'], lan: [688, 190, 92, 100, 'SerDes'], host: [864, 176, 128, 128, 'Router'],
};
const LINES = {	/* down from the OLT, up to it. cpu: the way when the switch does not route */
  fibre: ['M136 226H214', 'M214 254H136'], inner1: ['M306 226H334', 'M334 254H306'], hw: ['M334 226H660', 'M660 254H334'], inner2: ['M660 226H688', 'M688 254H660'], copper: ['M780 226H864', 'M864 254H780'],
  cpu: ['M334 226H470V148H524V226H660', 'M660 254H540V160H454V254H334'],
};

function drawing(pick) {
  const text = {}, box = {}, line = {};
  const root = s('svg', { class: 'hood', viewBox: '0 0 1000 330', role: 'group', 'aria-label': 'Traffic path' },
    s('rect', { class: 'h-stick', x: 190, y: 20, width: 614, height: 296, rx: 12 }), s('text', { class: 'h-cap', x: 246, y: 62 }, 'CONTROL PLANE'),
    text.cpu = s('text', { class: 'h-cap end', x: 748, y: 62 }), text.stick = s('text', { class: 'h-title', x: 206, y: 42 }));
  for (const [k, [down, up]] of Object.entries(LINES)) {
    line[k] = [s('path', { class: 'h-line ds', d: down }), s('path', { class: 'h-line us', d: up })];
    root.append(s('g', { class: 'h-way' }, s('path', { class: 'h-bed', d: down }), s('path', { class: 'h-bed', d: up }), line[k]));
  }
  for (const [k, [x, y, w, h, title]] of Object.entries(BOXES)) {
    const mid = x + w / 2, small = w < 100;
    text[k] = [0, 1, 2].map(i => s('text', { class: 'h-sub' + (small || k === 'switch' ? ' mid' : ''), x: small || k === 'switch' ? mid : x + 12, y: k === 'switch' ? [y + 20, y + 68, y + 112][i] : y + 38 + 16 * i }));
    box[k] = s('g', { class: 'h-box ' + k, tabindex: 0, role: 'button', 'aria-label': title }, s('rect', { x, y, width: w, height: h, rx: 9 }),
      k !== 'switch' && s('text', { class: 'h-name' + (small ? ' mid' : ''), x: small ? mid : x + 12, y: y + 20 }, title), text[k]);
    box[k].addEventListener('click', () => pick(k));
    box[k].addEventListener('keydown', ev => { if (ev.key === 'Enter' || ev.key === ' ') { ev.preventDefault(); pick(k); } });
  }
  /* The box of the switch is under the lines, its text over them */
  root.insertBefore(box.switch, root.querySelector('.h-way'));
  root.append(...Object.entries(box).filter(([k]) => k !== 'switch').map(([, b]) => b),
    text.down = s('text', { class: 'h-rate ds', x: 834, y: 218 }), text.up = s('text', { class: 'h-rate us', x: 834, y: 272 }),
    text.light = s('text', { class: 'h-rate ds', x: 163, y: 218 }), text.laser = s('text', { class: 'h-rate us', x: 163, y: 272 }));
  return {
    root, box,
    say(k, ...lines) { (Array.isArray(text[k]) ? text[k] : [text[k]]).forEach((t, i) => { t.textContent = lines[i] || ''; }); },
    /* bits per second: more of them, a faster line. Null or 0: it stands */
    flow(k, down, up) {
      [down, up].forEach((v, i) => {
        const l = line[k][i];
        l.classList.toggle('run', !!v && v > 200);
        if (v > 200) l.style.setProperty('--time', Math.max(0.35, 3.2 - 0.32 * Math.log2(v / 1000 + 1) * 0.55).toFixed(2) + 's');
      });
    },
    show(k, on) { line[k][0].parentNode.classList.toggle('off', !on); },
  };
}

/* ---- what happens to a frame */
function frame(half, b, vlan, vids) {
  const part = (name, bytes, grow, kind) => el('div', { class: 'part ' + (kind || ''), style: `flex: ${grow} 1 0` }, el('b', {}, name), el('span', {}, bytes));
  const lineOf = (title, sub, ...parts) => el('div', { class: 'frame' }, el('div', { class: 'frame-name' }, el('b', {}, title), el('span', {}, sub)), el('div', { class: 'frame-parts' }, parts));
  const mtu = half ? b.mtu || 1500 : 1500, mtu6 = half ? b.mtu6 || mtu : 1500;
  /* MSS: the data of a TCP segment without options */
  const ip = v => [part('IPv' + v, v === 4 ? '20 B' : '40 B', v === 4 ? 2 : 2.6, 'ip'), part('TCP', '20 B', 1.6), part('Data (MSS)', `up to ${v === 4 ? mtu - 40 : mtu6 - 60} B`, v === 4 ? 4.4 : 3.8)];
  const mss = (m, six = m) => [String(m), String(m - 40), String(six - 60)];
  if (half) return [
    ...(b.up && !b.prefix ? [4] : [4, 6]).flatMap(v => [
      lineOf('PON', `OLT - ONU, IPv${v}`, part('GEM', '5 B', 1.2, 'tag'), part('Ethernet', '14 B', 2), part(`VLAN ${vlan}`, '4 B', 1.8, 'tag'), part('PPPoE', '6 B', 1.5, 'tag'), part('PPP', '2 B', 1.2, 'tag'), ip(v)),
      lineOf('LAN', `ONU - Router, IPv${v}`, part('', '', 1.2, 'none'), part('Ethernet', '14 B', 2), part((v === 6 ? b.hardware6 : b.hardware) ? 'Removed by switch' : 'Removed by CPU', '', 4.5, 'gone'), ip(v))]),
    el('p', { class: 'mute' }, `Upstream: PPPoE session and VLAN ${vlan} are added by the ${b.hardware ? 'switch' : 'CPU'}. MTU ${mtu} is sent to the router by DHCP option 26.${mtu6 < mtu ? ` IPv6: MTU ${mtu6} by router advertisement.` : ''}`),
    b.up && el('h3', {}, 'Router Settings'),
    b.up && table(['WAN Interface', 'MTU', 'MSS IPv4', 'MSS IPv6'], [['IPoE (DHCP)', ...mss(mtu, mtu6)]]),
    b.up && el('p', { class: 'mute' }, 'Set this MTU on the WAN interface of the router when it does not accept DHCP option 26. IPv4 packets above it are fragmented by the CPU of the device. MSS: maximum value for a TCP MSS clamp on the router.')];
  const tag = vids.length ? `VLAN ${vids.length > 3 ? vids.length + ' IDs' : vids.join(', ')}` : 'VLAN any';
  return [
    ...[4, 6].flatMap(v => [
      lineOf('PON', `OLT - ONU, IPv${v}`, part('GEM', '5 B', 1.2, 'tag'), part('Ethernet', '14 B', 2), part(tag, '4 B', 2.4, 'tag'), ip(v)),
      lineOf('LAN', `ONU - Host, IPv${v}`, part('', '', 1.2, 'none'), part('Ethernet', '14 B', 2), part(tag, '4 B', 2.4, 'tag'), ip(v))]),
    el('p', { class: 'mute' }, 'Transparent bridge. The VLAN rules of the OLT are applied by the switch, refer to ', el('a', { href: '#vlan' }, 'VLAN Status'), '.'),
    el('h3', {}, 'Router Settings'),
    table(['WAN Interface', 'MTU', 'MSS IPv4', 'MSS IPv6'], [['IPoE (DHCP)', ...mss(1500)], ['PPPoE', ...mss(1492)]]),
    el('p', { class: 'mute' }, 'MSS: maximum value for a TCP MSS clamp on the router.')];
}

/* ---- the data of each part: st status, h hood, j vlans, x values between two answers */
const table = (heads, lines) => el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, heads.map(t => el('th', {}, t))), lines.map(l => el('tr', {}, l.map(c => c && c.cell ? el('td', { class: c.kind }, c.cell) : el('td', {}, c ?? '-'))))));

/* G.984.2 class B+, when the module names no limits: [high, low] of the light */
const CLASS = { 'Rx Power': [-8, -27], 'Tx Power': [5, 0.5] };

function limits(st, m) {
  const p = st.pon, f = (v, d, u) => v == null ? '-' : `${v.toFixed(d)} ${u}`;
  const list = [['Rx Power', p.rx_dbm, m?.limits?.rx_nw.map(dbm), 2, 'dBm'], ['Tx Power', p.tx_dbm, m?.limits?.tx_nw.map(dbm), 2, 'dBm'], ['Laser Bias', p.bias_ua == null ? null : p.bias_ua / 1000, m?.limits?.bias_ua.map(v => v / 1000), 1, 'mA'],
    ['Supply Voltage', p.supply_uv == null ? null : p.supply_uv / 1e6, m?.limits?.supply_uv.map(v => v / 1e6), 2, 'V'], ['Temperature', p.temperature_mc == null ? null : p.temperature_mc / 1000, m?.limits?.temperature_mc.map(v => v / 1000), 1, '\u00b0C']];
  return table(['Parameter', 'Value', 'State', 'Warning Range', 'Alarm Range'], list.map(([name, v, l, d, u]) => {
    /* All zero, or low above high: the module has none */
    const has = l && l[0] != null && l[2] != null && l[0] > (l[1] ?? -Infinity), std = !has && CLASS[name], out = (a, b) => v != null && (v > a || (b != null && v < b));
    const state = v == null || (!has && !std) ? ['-', ''] : std ? out(...std) ? ['Alarm', 'bad'] : ['Normal', 'good'] : out(l[0], l[1]) ? ['Alarm', 'bad'] : out(l[2], l[3]) ? ['Warning', 'warn'] : ['Normal', 'good'];
    const range = (low, high) => has ? `${f(low, d, '').trim()} to ${f(high, d, u)}` : '-';
    return [name, f(v, d, u), { cell: state[0], kind: state[1] }, has && range(l[3], l[2]), has ? range(l[1], l[0]) : std ? `${std[1]} to ${std[0]} ${u} (class B+)` : null];
  }));
}

const DETAILS = {
  olt: ['OLT', ({ st, j }) => [rows([['Vendor', j.olt ? vendor(j.olt) : null], ['VLAN', j.vlans.map(v => v.vid).join(', ') || (j.all_pass ? 'Any' : null)], ['ONU ID', st.pon.onu_id], ['PPPoE AC', [...new Set(j.scan.results.filter(r => r.name).map(r => `${r.name} (VLAN ${r.vid})`))].join(', ') || null]]),
    links(['vlan', 'VLAN Status'], ['topology', 'OMCI Topology'])]],
  optics: ['BOSA / Optics', ({ st, h: { pon, module } }) => { const h = { pon, module: module?.blank ? null : module }; return [limits(st, h.module), rows([['Class', 'B+, Rx -27 to -8 dBm'], ['Wavelength', `Rx 1490 nm, Tx ${h.module?.wavelength || 1310} nm`], ['Laser Driver', DRIVER[h.pon.laser_driver] || h.pon.laser_driver], ['Laser', h.pon.laser ? 'On' : 'Off'],
      h.module && ['Module Vendor', h.module.vendor], h.module && ['Part Number', h.module.part], h.module && ['Revision', h.module.revision], h.module && ['Serial Number', h.module.serial], h.module && ['Date Code', h.module.date]]),
    h.module ? h.module.external && el('p', { class: 'mute' }, 'External calibration: the ranges are raw values.') : el('p', { class: 'mute' }, module?.blank ? 'The module EEPROM is blank.' : 'Module EEPROM not available.')]; }],
  ploam: ['GPON MAC / PLOAM', ({ st, h }) => [rows([['ONU State', `${st.pon.state} (${STATES[st.pon.state] || '-'})`, st.pon.state === 'O5' ? 'good' : 'bad'], ['Time in State', time(st.pon.state_seconds)], ['ONU ID', st.pon.onu_id], ['Alloc-ID', h.pon.alloc_ids],
      ['Equalization Delay', h.pon.delay_bits == null ? null : `${num(h.pon.delay_bits)} bit (${(h.pon.delay_bits / 1244.16).toFixed(1)} \u00b5s)`], ['PLOAM Rx / Tx', `${num(h.pon.ploam_received)} / ${num(h.pon.ploam_sent)}`], ['PLOAM Not Sent', num(h.pon.ploam_not_sent)],
      ['Deactivated by OLT', num(h.pon.deactivated)], ['TO1 / TO2 Expired', `${num(h.pon.to1)} / ${num(h.pon.to2)}`], ['REI Sent', num(h.pon.rei)]]),
    rows([['BIP Errors', `${num(st.pon.bip_bits)} bit`], ['FEC Uncorrected', num(st.pon.fec_lost_words)], ['FEC Corrected', num(h.counters.ds_fec_corrected_words)], ['GEM HEC Corrected', num(h.counters.ds_gem_hec_corrected)], ['GEM Delineation Lost', num(h.counters.ds_gem_lost)],
      ['PLOAM CRC Errors', num(h.counters.ds_ploam_crc_errors)], ['BWmap CRC Errors', num(h.counters.ds_bwmap_crc_errors)], ['Superframe Lost', num(h.counters.ds_superframe_lost)]]), links(['logger', 'PON Logger'])]],
  omci: ['OMCI', ({ h, st }) => {
    const o = h.omci;
    if (!o) return [el('p', {}, 'No OMCI data. ONU state O5 required.')];
    const known = o.classes.filter(c => c.answer === 'known'), other = o.classes.filter(c => c.answer !== 'known'), sum = l => l.reduce((n, c) => n + c.requests, 0);
    return [rows([['Requests', num(o.requests)], ['Known ME', `${num(sum(known))} requests, ${known.length} ME classes`, 'good'], ['Unknown ME', other.length ? `${num(sum(other))} requests, ${other.length} ME class${other.length > 1 ? 'es' : ''}` : '0', other.length ? 'warn' : 'good'],
        ['Refused', num(o.failed), o.failed ? 'warn' : 'good'], ['Repeated by OLT', num(o.repeated)], ['Invalid (CRC, length)', num(o.dropped), o.dropped ? 'warn' : ''], ['Extended Format', num(o.extended)], ['MIB Reset', num(o.resets)], ['Last Request', o.quiet == null ? null : `${time(o.quiet)} ago`], ['Emulated ONT', st.device.ont]]),
      other.length > 0 && [el('h3', {}, 'Unknown ME'), table(['ME', 'Requests', 'Reply'], other.map(c => [c.class, num(c.requests), c.answer === 'fake' ? { cell: 'Fake OK', kind: 'warn' } : { cell: 'Unknown managed entity', kind: 'bad' }]))],
      el('h3', {}, 'Known ME'), table(['ME', 'Name', 'Requests', 'Refused'], known.sort((a, b) => a.class - b.class).map(c => [c.class, c.name, num(c.requests), c.failed ? { cell: `${c.failed}, result ${c.result}`, kind: 'warn' } : '0'])),
      el('h3', {}, 'Message Types'), table(['Type', 'Requests'], o.types.map(([t, n]) => [t, num(n)])), links(['topology', 'OMCI Topology'], ['advanced', 'OMCI Fake OK'])];
  }],
  pppoe: ['PPPoE Client', ({ st: { half_bridge: b }, j }) => [b.on ? rows([['Session', b.up ? 'Connected' : 'Disconnected', b.up ? 'good' : 'bad'], ['VLAN ID', j.half_bridge_vlan], b.up && ['Session Time', time(b.seconds)], b.up && ['IP Address', b.address], b.up && ['Gateway', b.gateway], b.up && ['MTU', b.mtu6 && b.mtu6 !== b.mtu ? `IPv4 ${b.mtu}, IPv6 ${b.mtu6}` : b.mtu], b.up && b.prefix && ['IPv6 Prefix', b.prefix], b.up && ['Forwarding', ...forwarding(b)]])
    : el('p', {}, 'Disabled. Bridge mode: the router is the PPPoE client.'), links(['halfbridge', 'PPPoE Half-Bridge'])]],
  dhcp: ['DHCP Server', ({ st: { half_bridge: b } }) => [b.on ? rows([['State', b.up ? 'Active' : 'Waiting for PPPoE session', b.up ? 'good' : 'warn'], b.up && ['Address Offered', b.address], b.up && ['Gateway Offered', '198.51.100.1'], b.up && ['MTU Offered', b.mtu], ['Router', b.router ? 'Lease bound' : 'No lease', b.router ? 'good' : 'warn'], b.up && ['DNS', b.dns]])
    : el('p', {}, 'Disabled. Bridge mode: the DHCP server of the ISP is reached through the bridge.'), links(['session', 'DHCP Leases'])]],
  switch: ['Switch / Forwarding', ({ st, h, j, x }) => {
    const b = st.half_bridge, gem = new Map(h.bridge.up.map(([, g, q]) => [q, g]));
    return [rows([['Mode', b.on ? 'PPPoE Half-Bridge' : 'Transparent bridge'], b.up && ['Forwarding', ...forwarding(b)], ['Traffic', `\u25bc ${bitrate(x.down)}, \u25b2 ${bitrate(x.up)}`], ['Frames from PON to CPU', num(h.nic.rx_pon) + (x.cpu == null ? '' : ` (${x.cpu.toFixed(1)}/s)`)], ['GEM Frames Rx', num(h.counters.ds_gem_frames)], ['VLAN Rules', j.rules.length]]),
      el('h3', {}, 'Upstream Queues'), table(['Queue', 'GEM Port', 'T-CONT', 'Scheduler'], h.bridge.queues.map(([q, t, w]) => [q, (gem.get(q) ?? '-') + (b.on && q === h.bridge.queues.at(-1)[0] && !w ? ' (LCP)' : ''), t, PRIORITY(w)])),
      el('h3', {}, 'Downstream GEM Ports'), el('p', {}, h.bridge.down.map(([, g, t]) => el('span', { class: 'chip' }, g + (t === 3 ? ' multicast' : '')))), links(['qos', 'QoS Mapper'], ['vlan', 'VLAN Status'])];
  }],
  lan: ['LAN SerDes', ({ st, h }) => [rows([['Mode', MODES[st.host.mode] || st.host.mode], ['Setting', h.host.set === 'auto' ? 'Auto' : h.host.set], ['Link', st.host.link ? 'Up' : 'Down', st.host.link ? 'good' : 'bad'], ['Sync', h.host.sync ? 'Yes' : 'No', h.host.sync ? 'good' : 'bad'], ['Signal', h.host.signal ? 'Yes' : 'No', h.host.signal ? 'good' : 'bad'],
      ['Detection', h.host.reason], ['Last Change', h.host.changed == null ? null : `${time(h.host.changed)} ago`], ['SerDes Writes', num(h.host.writes)], ['Frames Rx', num(h.host.frames)], ['Flow Control (Tx)', h.host.pause ? 'On' : 'Off'], ['EEPROM to Host', st.host.eeprom]]), links(['host', 'LAN Port'])]],
  host: ['Router / Host', ({ st, j }) => [rows([['Interface Speed', st.host.link ? MODES[st.host.mode] : 'Link down', st.host.link ? '' : 'bad'], ['Receives', st.half_bridge.on ? 'Untagged IPoE, WAN IP address by DHCP' : 'VLANs of the OLT'], st.half_bridge.up && ['IP Address', st.half_bridge.address], ['Other VLANs', j.vlans.map(v => v.vid).filter(v => v !== j.half_bridge_vlan).join(', ') || null],
      ['Data to Router', bytes(st.ports.host_tx_bytes)], ['Data from Router', bytes(st.ports.host_rx_bytes)]])]],
  soc: ['SoC', ({ st, h, x }) => { const d = st.device; return [rows([['CPU', d.cpu], ['CPU Usage', x.busy == null ? null : `${x.busy.toFixed(0)} %`], ['Load Average', d.load], ['Memory Used', `${num(d.memory_total - d.memory_free)}K / ${num(d.memory_total)}K`], ['Chip Temperature', st.ports.chip_mc == null ? null : `${(st.ports.chip_mc / 1000).toFixed(1)}\u00b0C`],
      ['Kernel', d.kernel], ['Firmware', d.version], ['Active Image', d.slot], ['Uptime', time(d.uptime)]]), el('h3', {}, 'Interrupts'), table(['Source', 'Count', 'Rate'], h.irqs.map(([n, c]) => [n, num(c), x.irq[n] == null ? '-' : `${x.irq[n].toFixed(0)}/s`]))]; }],
};
const links = (...l) => el('p', { class: 'hood-links' }, l.map(([to, name]) => el('a', { href: '#' + to }, name)));
const bytes = v => { if (v == null) return '-'; const u = ['B', 'KB', 'MB', 'GB', 'TB']; let i = 0; while (v >= 1000 && i < 4) { v /= 1000; i++; } return `${v.toFixed(i ? 1 : 0)} ${u[i]}`; };

export async function show(page) {
  let chosen = 'optics', st, h, j, last, lastAt, lastHood, hoodAt;
  const x = { irq: {} }, pickBar = el('div', { class: 'tabs' }), detail = el('div'), title = el('h2'), mode = el('span', { class: 'chip on' }), frames = el('div'), notes = el('div');
  const d = drawing(k => { choose(k); detail.closest('.card').scrollIntoView({ block: 'nearest', behavior: 'smooth' }); });
  const buttons = Object.entries(DETAILS).map(([k, [name]]) => [k, el('button', { type: 'button', onclick: () => choose(k) }, name)]);
  pickBar.append(...buttons.map(([, b]) => b));
  const details = () => {
    title.textContent = DETAILS[chosen][0];
    const top = detail.scrollTop;
    detail.replaceChildren(...DETAILS[chosen][1]({ st, h, j, x }).flat(Infinity).filter(Boolean));
    detail.scrollTop = top;
  };
  function choose(k) {
    chosen = k;
    buttons.forEach(([n, b]) => b.setAttribute('aria-pressed', String(n === k)));
    Object.entries(d.box).forEach(([n, b]) => b.classList.toggle('on', n === k));
    details();
  }
  const paint = () => {
    const p = st.pon, b = st.half_bridge, half = b.on, up5 = p.state === 'O5', link = st.host.link, cpu = half && !b.hardware, vids = j.vlans.map(v => v.vid), others = vids.filter(v => v !== j.half_bridge_vlan);
    showState(st);
    mode.textContent = !half ? 'Transparent Bridge' : `PPPoE Half-Bridge, ${cpu ? 'CPU' : 'hardware'} forwarding`;
    d.say('stick', `${(st.device.board || '').toUpperCase()} RTL9601D`);
    d.say('cpu', x.busy == null ? 'CPU' : `CPU ${x.busy.toFixed(0)} %`);
    d.say('olt', j.olt ? vendor(j.olt) : '-', up5 ? `ONU ID ${p.onu_id}` : 'Not in service', vids.length ? `VLAN ${vids.length > 3 ? vids.length + ' IDs' : vids.join(' ')}` : '');
    d.say('ploam', p.state || '-', STATES[p.state] || '');
    const o = h.omci, unknown = o ? o.classes.filter(c => c.answer !== 'known').length : 0;
    d.say('omci', o ? `${num(o.requests)} requests` : '-', o ? `${unknown} unknown ME` : '');
    d.say('pppoe', half ? b.up ? 'Connected' : 'Disconnected' : 'Not used', half && b.up ? `VLAN ${j.half_bridge_vlan ?? '-'}` : '');
    d.say('dhcp', half ? b.router ? 'Lease bound' : 'No lease' : 'Not used', half && b.up ? 'WAN IP to router' : '');
    d.say('optics', p.temperature_mc == null ? '-' : `${(p.temperature_mc / 1000).toFixed(1)}\u00b0C`, p.bias_ua ? `${(p.bias_ua / 1000).toFixed(1)} mA` : '', (DRIVER[h.pon.laser_driver] || '').split(' ')[0]);
    d.say('lan', link ? (MODES[st.host.mode] || '').split(',')[0] : 'No link', link ? (MODES[st.host.mode] || '').split(', ')[1] || '' : '');
    d.say('host', link ? (half ? 'Untagged IPoE' : 'Tagged VLANs') : 'Link down', half && b.up ? b.address : '', half && b.up ? `MTU ${b.mtu}` : '');
    d.say('switch', cpu ? '' : `DATA PLANE, ${half ? 'ROUTED' : 'BRIDGED'} IN HARDWARE`, cpu ? '' : half ? `\u25bc PPPoE, VLAN ${j.half_bridge_vlan ?? '-'} removed   \u25b2 added` : 'VLAN rules of the OLT',
      half ? [cpu && 'Routed by CPU', others.length && `VLAN ${others.join(', ')}: bridged`].filter(Boolean).join('. ') : vids.length ? `VLAN ${vids.join(', ')}` : 'All VLANs');
    d.say('light', p.rx_dbm == null ? 'LOS' : `${p.rx_dbm.toFixed(1)} dBm`);
    d.say('laser', p.tx_dbm == null || !up5 ? '' : `${p.tx_dbm.toFixed(1)} dBm`);
    d.say('down', bitrate(x.down)); d.say('up', bitrate(x.up));
    const down = up5 ? x.down : null, up = up5 ? x.up : null;
    for (const k of ['fibre', 'inner1', 'inner2', 'copper']) d.flow(k, down, up);
    d.show('hw', !cpu); d.show('cpu', cpu); d.flow('hw', cpu ? 0 : down, cpu ? 0 : up); d.flow('cpu', cpu ? down : 0, cpu ? up : 0);
    for (const k of ['pppoe', 'dhcp']) d.box[k].classList.toggle('dim', !half);
    [['olt', up5], ['ploam', up5], ['omci', !unknown, true], ['optics', p.rx_dbm != null], ['lan', link], ['host', link], ...(half ? [['pppoe', b.up], ['dhcp', b.router, true]] : [])].forEach(([k, good, soft]) => { d.box[k].classList.toggle('bad', !good && !soft); d.box[k].classList.toggle('warn', !good && !!soft); });
    /* Only the frames scroll on a narrow screen */
    const parts = frame(half, b, j.half_bridge_vlan ?? '-', vids).filter(Boolean), drawn = e => e.classList.contains('frame');
    frames.replaceChildren(...parts.filter(drawn));
    notes.replaceChildren(...parts.filter(e => !drawn(e)));
    details();
  };
  const hood = async () => {
    const [n, v] = await Promise.all([api('hood'), api('vlans')]), at = performance.now(), dt = (at - hoodAt) / 1000;
    if (lastHood && dt > 1) {
      const old = new Map(lastHood.irqs);
      x.irq = Object.fromEntries(n.irqs.filter(([k, c]) => c >= (old.get(k) ?? Infinity)).map(([k, c]) => [k, (c - old.get(k)) / dt]));
      x.cpu = n.nic.rx_pon >= lastHood.nic.rx_pon ? (n.nic.rx_pon - lastHood.nic.rx_pon) / dt : null;
    }
    h = lastHood = n; hoodAt = at; j = v;
  };
  const read = async () => {
    const n = await api('status'), at = performance.now(), dt = (at - lastAt) / 1000;
    if (last) {
      x.down = rate(last, n, 'pon_rx_bytes', dt); x.up = rate(last, n, 'pon_tx_bytes', dt);
      const all = n.device.cpu_total - last.device.cpu_total;
      x.busy = all > 0 ? 100 * (1 - (n.device.cpu_idle - last.device.cpu_idle) / all) : null;
    }
    st = last = n; lastAt = at;
  };
  await Promise.all([hood(), read()]);
  page.append(...head('Under the Hood', 'This page shows the traffic path through the device and the status of each component. Select a component for details.'),
    card(null, el('div', { class: 'hood-head' }, el('h2', {}, 'Traffic Path'), mode, el('span', { class: 'gap' }), el('a', { href: '#overview' }, 'Device Status')), el('div', { class: 'scroll' }, d.root)),
    card('Frame Format', el('div', { class: 'scroll' }, el('div', { class: 'frames' }, frames)), notes), el('section', { class: 'card' }, pickBar, title, detail));
  paint();
  choose(chosen);
  const ends = [every(2, async () => { await read(); paint(); }), every(10, hood)];
  return () => ends.forEach(e => e());
}
