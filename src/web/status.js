// SPDX-License-Identifier: GPL-2.0-only
/* Status > Overview, System > Logs */
import { api, card, el, every, head, rows, showState } from './app.js';

const MODES = { 1: '1000BASE-X, 1G', 3: 'SGMII, 1G', 4: 'HiSGMII, 2.5G', 6: '2500BASE-X, 2.5G', 7: 'SGMII forced, 1G' };
const STATES = { O1: 'Initial', O2: 'Standby', O3: 'Serial Number', O4: 'Ranging', O5: 'Operation', O6: 'POPUP', O7: 'Emergency Stop' };

export function time(s) {
  if (s == null) return '-';
  const d = Math.floor(s / 86400), h = Math.floor(s / 3600) % 24, m = Math.floor(s / 60) % 60;
  return d ? `${d} d ${h} h ${m} min` : h ? `${h} h ${m} min` : `${m} min ${Math.floor(s) % 60} s`;
}

/* Class B+, G.984.2: an ONU receives from -27 to -8 dBm. The bar goes from -30 to -5. */
function light(dbm) {
  if (dbm == null) return null;
  const mark = el('i');
  mark.style.left = `calc(${Math.min(100, Math.max(0, (dbm + 30) / 25 * 100))}% - 2px)`;
  return [el('div', { class: 'light', role: 'img', 'aria-label': `Rx power ${dbm} dBm, range -27 to -8` }, mark),
    el('div', { class: 'ends' }, el('span', {}, '-30'), el('span', {}, 'Class B+: -27 to -8 dBm'), el('span', {}, '-5'))];
}

function draw(s) {
  const d = s.device, p = s.pon, h = s.host, b = s.half_bridge, used = d.memory_total - d.memory_free;
  const bar = el('i');
  bar.style.width = `${d.memory_total ? 100 * used / d.memory_total : 0}%`;
  const by = on => on ? 'Hardware' : 'CPU';
  return el('div', { class: 'cards' },
    card('System', rows([['Host Name', d.hostname], ['Board', d.board?.toUpperCase()], ['Firmware Version', d.version], ['Kernel Version', d.kernel],
      ['Active Slot', d.slot], ['Uptime', time(d.uptime)], ['Load Average', d.load], ['ONT Preset', d.ont]]),
      el('div', { class: 'bar' }, bar), el('div', { class: 'ends' }, el('span', {}, 'Memory'), el('span', {}, `${(used / 1024).toFixed(1)} of ${(d.memory_total / 1024).toFixed(1)} MiB`))),
    card('PON', rows([['ONU State', `${p.state || '-'} ${STATES[p.state] || ''}`, p.state === 'O5' ? 'good' : 'warn'], ['State Duration', time(p.state_seconds)], ['ONU ID', p.onu_id],
      ['Rx Power', p.rx_dbm == null ? 'LOS' : `${p.rx_dbm.toFixed(2)} dBm`, p.rx_dbm == null ? 'bad' : '']]), light(p.rx_dbm),
      rows([['Tx Power', p.tx_dbm == null ? '-' : `${p.tx_dbm.toFixed(2)} dBm`], ['Bias Current', p.bias_ua == null ? null : `${(p.bias_ua / 1000).toFixed(1)} mA`],
        ['Temperature', p.temperature_mc == null ? null : `${(p.temperature_mc / 1000).toFixed(1)} \u00b0C`, p.temperature_mc > 85000 ? 'warn' : ''],
        ['BIP Errors', p.bip_bits], ['FEC Uncorrected', p.fec_lost_words, p.fec_lost_words ? 'warn' : '']])),
    card('LAN Port', rows([['Link', h.link ? 'Up' : 'Down', h.link ? 'good' : 'bad'], ['SerDes Mode', MODES[h.mode] || h.mode], ['Configured Mode', h.set],
      ['Last Change', time(h.changed)], ['Reason', h.reason]])),
    card('PPPoE Half-Bridge', b.on ? rows([['Session', b.up ? 'Connected' : 'Disconnected', b.up ? 'good' : 'bad'], b.up && ['Session Time', time(b.seconds)],
      b.up && ['IP Address', b.address], b.up && ['Gateway', b.gateway], b.up && ['MTU', b.mtu], b.up && ['DNS', b.dns], b.up && b.prefix && ['IPv6 Prefix', b.prefix],
      b.up && b.dns6 && ['IPv6 DNS', b.dns6], b.up && ['DHCP Lease', b.router ? 'Bound' : 'None', b.router ? '' : 'warn'],
      b.up && ['IPv4 Forwarding', by(b.hardware)], b.up && b.prefix && ['IPv6 Forwarding', by(b.hardware6)]])
      : [el('p', { class: 'mute' }, 'Disabled. Bridge mode.'), el('a', { href: '#halfbridge' }, 'Configure')]));
}

export async function overview(page) {
  const box = el('div');
  const read = async () => { const s = await api('status'); showState(s); box.replaceChildren(draw(s)); };
  page.append(...head('Device Status', 'This page shows the current status of the device.'), box);
  await read();
  return every(5, read);
}

export async function log(page) {
  const pre = el('pre', { class: 'mono tall', tabindex: 0 });
  const read = async () => { pre.textContent = (await api('log')).replace(/^<\d+>/gm, '') || '(empty)'; };
  page.append(...head('System Log', 'Kernel log. Timestamp: seconds since boot.'), el('div', { class: 'card' }, pre), el('p', {}, el('button', { onclick: read }, 'Refresh')));
  await read();
  pre.scrollTop = pre.scrollHeight;
}
