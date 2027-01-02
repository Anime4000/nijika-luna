// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Status > Device Status, System > System Log. The cards follow the Device page of rtl9601-nijika-ui and
 * the status page of Peter-PON */
import { api, card, el, every, head, rows, showState } from './app.js';
import { privateMe, vendor as VENDORS } from './service.js';
import { drawStick, lightBar } from './stick.js';

export const MODES = { 1: '1000BASE-X, 1G', 3: 'SGMII, 1G', 4: 'HiSGMII, 2.5G', 6: '2500BASE-X, 2.5G', 7: 'SGMII forced, 1G' };
export const STATES = { O1: 'Initial', O2: 'Standby', O3: 'Serial Number', O4: 'Ranging', O5: 'Operation', O6: 'POPUP', O7: 'Emergency Stop' };

export function time(s) {
  if (s == null) return '-';
  const d = Math.floor(s / 86400), h = Math.floor(s / 3600) % 24, m = Math.floor(s / 60) % 60;
  return d ? `${d}d ${h}h ${m}m` : h ? `${h}h ${m}m` : m ? `${m}m` + (Math.floor(s) % 60 ? ` ${Math.floor(s) % 60}s` : '') : `${Math.floor(s)}s`;
}

const VERDICT = { rx: [-27, -8], tx: [0.5, 5] };	/* class B+, G.984.2 */
function verdict(v, [low, high]) {
  if (v == null) return 'none';
  const edge = (high - low) * 0.16;
  return v < low || v > high ? 'bad' : v - low < edge || high - v < edge ? 'warn' : 'good';
}

export function bitrate(v) {
  if (v == null) return '-';
  const u = ['bit/s', 'kbit/s', 'Mbit/s', 'Gbit/s'];
  let i = 0;
  while (v >= 1000 && i < 3) { v /= 1000; i++; }
  return (i ? v.toFixed(v < 10 ? 2 : v < 100 ? 1 : 0) : Math.round(v)) + ' ' + u[i];
}

/* Bits per second between two answers. A counter that went back was reset: no value. */
export function rate(a, b, key, seconds) {
  const d = a && a.ports[key] != null && b.ports[key] != null ? b.ports[key] - a.ports[key] : -1;
  return d < 0 || seconds < 0.5 ? null : d * 8 / seconds;
}

/* Downstream of the whole PON: each frame of 125 us has 38880 bytes, and what is not idle GEM frames
 * of 5 bytes is for some ONU. With FEC 153 blocks of 16 bytes are parity. */
export function ponLoad(a, b, seconds) {
  if (!a || a.pon.ds_frames == null || b.pon.ds_frames == null || a.pon.ds_fec !== b.pon.ds_fec) return null;
  const frames = b.pon.ds_frames - a.pon.ds_frames, idle = b.pon.ds_gem_idle - a.pon.ds_gem_idle;
  if (frames <= 0 || idle < 0 || frames > seconds * 8000 * 1.5 + 8000) return null;
  const all = 38880 - (b.pon.ds_fec ? 153 * 16 : 0), used = all - idle * 5 / frames;
  return used < 0 || used > all ? null : { percent: 100 * used / all, mbps: used * 0.064, of: all * 0.064 };
}

/* [text, kind]: a CPU that only waits for a router is no fault, a switch that refuses is one */
const REASON = { router: ', no router connected', refused: ', rejected by switch', disabled: ', hardware forwarding disabled', subnet: ', routed prefix' };
export function forwarding(b) {
  const by = on => on ? 'Hardware' : 'CPU';
  return [`IPv4: ${by(b.hardware)}` + (b.prefix ? `, IPv6: ${by(b.hardware6)}` : '') + (b.hardware ? '' : REASON[b.cpu_reason] || ''), b.hardware ? 'good' : b.cpu_reason === 'refused' ? 'bad' : ''];
}

export async function overview(page) {
  const cell = {}, list = (name, rows_) => el('dl', {}, rows_.map(([k, t]) => [el('dt', {}, t), cell[name + k] = el('dd', {}, '-')]));
  const set = (k, v, c) => { cell[k].textContent = v ?? '-'; cell[k].className = c || ''; };
  const stat = (k, title, sub, ...more) => {
    cell[k] = el('strong', { class: 'dot' }, '-');
    cell[k + 'sub'] = el('small', {}, sub);
    return el('div', { class: 'stat' }, el('span', { class: 'stat-label' }, title), cell[k], more, cell[k + 'sub']);
  };
  const put = (k, v, c, sub) => { cell[k].textContent = v ?? '-'; cell[k].className = 'dot ' + (c || 'none'); if (sub != null) cell[k + 'sub'].textContent = sub; };
  const memory = el('i'), shared = el('i'), light = lightBar(VERDICT.rx), stick = drawStick('GPON-ONU-SFP2GFX');
  const vlans = el('div', { class: 'vlans' }), sharedText = el('p', { class: 'mute' }, 'Measuring...'), half = el('div');
  page.append(...head('Device Status', 'This page shows the current status of the device.'),
    el('div', { class: 'cards even' },
      card('SFP', list('d', [['host', 'Hostname'], ['board', 'Board'], ['cpu', 'Architecture'], ['fw', 'Firmware Version'], ['kernel', 'Kernel Version'], ['slot', 'Active Image'],
        ['up', 'Uptime'], ['time', 'System Time'], ['load', 'Load Average'], ['mem', 'Memory Usage']]), el('div', { class: 'bar' }, memory)),
      card('ONT', list('o', [['ip', 'IP Address'], ['mask', 'Subnet Mask'], ['mac', 'MAC Address'], ['lan', 'Interface Speed'], ['sn', 'SN'], ['model', 'ONU Model'], ['olt', 'OLT'], ['private', 'Private ME']]),
        el('p', { class: 'ends' }, el('span', {}, 'VLAN'), el('span', {}, 'Provisioned by OLT')), vlans)),
    card('PON', el('div', { class: 'pon' }, stick.s, el('div', { class: 'stats' }, stat('state', 'ONU State', 'Up'), stat('rx', 'Rx Power', '1490 nm, downstream', light.el), stat('tx', 'Tx Power', '1310 nm, upstream'),
      stat('temp', 'Temperature', 'Module / SoC'), stat('traffic', 'Traffic', 'PON port counters'), stat('err', 'BIP / FEC Errors', 'BIP bits / uncorrected code words'))),
      el('p', { class: 'under' }, el('a', { href: '#hood' }, 'Under the Hood \u25ba'))),
    card('Shared PON (All ONUs)', el('div', { class: 'bar big' }, shared), el('div', { class: 'ends' }, ['0%', '25%', '50%', '75%', '100%'].map(t => el('span', {}, t))), sharedText),
    card('PPPoE Half-Bridge', half));
  let last = null, lastAt = 0, lined = false;
  const read = async () => {
    const s = await api('status'), at = performance.now(), dt = (at - lastAt) / 1000, d = s.device, p = s.pon, h = s.host, b = s.half_bridge, o = s.ont;
    showState(s);
    const used = d.memory_total - d.memory_free, percent = d.memory_total ? 100 * used / d.memory_total : 0;
    const busy = last && d.cpu_total > last.device.cpu_total ? 100 * (1 - (d.cpu_idle - last.device.cpu_idle) / (d.cpu_total - last.device.cpu_total)) : null;
    set('dhost', d.hostname); set('dboard', d.board && `${d.board.toUpperCase()} (RTL9601D)`); set('dcpu', d.cpu); set('dfw', d.version); set('dkernel', d.kernel && 'Linux ' + d.kernel);
    set('dslot', d.slot); set('dup', time(d.uptime)); set('dtime', s.time.now || 'Not synchronized'); set('dload', d.load && d.load.replace(/ /g, ', ') + (busy == null ? '' : ` (${busy.toFixed(0)}%)`));
    set('dmem', `${used}K / ${d.memory_total}K (${percent.toFixed(0)}%)`);
    memory.style.width = percent + '%';
    set('oip', o.ip); set('omask', o.mask); set('omac', o.mac); set('olan', h.link ? MODES[h.mode] || h.mode : 'Link down', h.link ? '' : 'bad'); set('osn', o.serial); set('omodel', d.ont);
    const rx = verdict(p.rx_dbm, VERDICT.rx), down = rate(last, s, 'pon_rx_bytes', dt), up = rate(last, s, 'pon_tx_bytes', dt);
    put('state', `${p.state || '-'} (${STATES[p.state] || '-'})`, p.state === 'O5' ? 'good' : 'bad', `Up: ${time(p.state_seconds)}, ONU ID: ${p.onu_id ?? '-'}`);
    put('rx', p.rx_dbm == null ? 'LOS' : `${p.rx_dbm.toFixed(1)} dBm`, p.rx_dbm == null ? 'bad' : rx, '1490 nm, downstream' + ({ warn: ', near limit', bad: ', out of range' }[rx] || ''));
    light.set(p.rx_dbm, rx);
    put('tx', p.tx_dbm == null ? null : `${p.tx_dbm.toFixed(1)} dBm`, verdict(p.tx_dbm, VERDICT.tx), `1310 nm, upstream` + (p.bias_ua ? `, bias ${(p.bias_ua / 1000).toFixed(1)} mA` : ''));
    const c = v => v == null ? '-' : `${(v / 1000).toFixed(1)}\u00b0C`;
    put('temp', `${c(p.temperature_mc)} / ${c(s.ports.chip_mc)}`, p.temperature_mc == null ? 'none' : p.temperature_mc > 85000 || s.ports.chip_mc > 95000 ? 'warn' : 'good');
    cell.traffic.className = 'flow';
    cell.traffic.replaceChildren(...[['ds', '\u25bc', down], ['us', '\u25b2', up]].flatMap(([c, a, v]) => [el('span', { class: c }, a), el('span', { class: c }, bitrate(v))]));
    put('err', `${p.bip_bits ?? '-'} / ${p.fec_lost_words ?? '-'}`, p.fec_lost_words ? 'warn' : 'good');
    stick.set({ rx: p.rx_dbm, los: p.rx_dbm == null, laser: p.state !== 'O1' && p.state !== 'O7' && p.tx_dbm != null, down, up });
    const l = p.state === 'O5' ? ponLoad(last, s, dt) : null;
    shared.style.width = l ? Math.max(0.4, l.percent) + '%' : '0';
    shared.className = l && l.percent >= 80 ? 'bad' : l && l.percent >= 50 ? 'warn' : '';
    sharedText.textContent = p.state !== 'O5' ? 'ONU state O5 required.' : l ? `Downstream utilization: ${l.percent.toFixed(1)}%, ${l.mbps.toFixed(l.mbps < 100 ? 1 : 0)} of ${l.of.toFixed(0)} Mbit/s.` : p.ds_frames == null ? 'Not available.' : 'Measuring...';
    half.replaceChildren(b.on ? rows([['Session', b.up ? 'Connected' : 'Disconnected', b.up ? 'good' : 'bad'], b.up && ['Session Time', time(b.seconds)], b.up && ['IP Address', b.address], b.up && ['Gateway', b.gateway],
      b.up && ['MTU / MRU', `${b.mtu} / ${b.mru ?? '-'}`], b.up && ['DNS', b.dns], b.up && b.address6 && ['IPv6 Address', b.address6], b.up && b.prefix && ['IPv6 Prefix', b.prefix], b.up && b.dns6 && ['IPv6 DNS', b.dns6], b.up && ['DHCP Lease', b.router ? 'Bound' : 'None', b.router ? '' : 'warn'],
      b.up && ['Forwarding', ...forwarding(b)]]) : el('p', { class: 'mute' }, 'Disabled. Bridge mode. ', el('a', { href: '#halfbridge' }, 'Configure')));
    last = s;
    lastAt = at;
    if (p.state !== 'O5') lined = false;
    if (!lined) {
      const j = await api('vlans');
      lined = j.have && p.state === 'O5';
      set('oolt', j.olt ? VENDORS(j.olt) : null);
      set('oprivate', privateMe(j.private_me));
      cell.oprivate.title = j.private_me?.classes.join(', ') || '';
      vlans.replaceChildren(...(j.vlans.length ? j.vlans.map(v => el('a', { class: 'vlan', href: '#vlan' }, el('strong', {}, v.vid), el('span', {}, v.unis.map(u => el('span', { class: 'chip ' + (u === 'PPTP' ? 'on' : 'good') }, u))))) : [el('p', { class: 'mute' }, j.all_pass ? 'No VLAN configured by OLT. All VLANs are forwarded.' : 'No VLAN configured by OLT.')]));
    }
  };
  await read();
  const end = every(3, read);
  return () => { end(); stick.stop(); };
}

export async function log(page) {
  const pre = el('pre', { class: 'mono tall', tabindex: 0 });
  const read = async () => { pre.textContent = (await api('log')).replace(/^<\d+>/gm, '') || '(empty)'; };
  page.append(...head('System Log', 'This page shows the kernel log. Timestamp: seconds since boot.'), el('div', { class: 'card' }, pre), el('p', {}, el('button', { onclick: read }, 'Refresh')));
  await read();
  pre.scrollTop = pre.scrollHeight;
}
