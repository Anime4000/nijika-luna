// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* The pages with settings. Each field is made from the table of the unit, /api/settings. */
import { api, card, change, el, every, head, note, rows, tabs } from './app.js';
import { Mib, filterVlans, hex4 } from './service.js';
import { time } from './status.js';

const LABEL = { HALF_BRIDGE: 'Enable', PPPOE_VLAN: 'VLAN ID', PPPOE_USER: 'User Name', PPPOE_PASSWORD: 'Password', PPPOE_MTU: 'MTU', PPPOE_IGNORE_MAX_PAYLOAD: 'Ignore PPP-Max-Payload',
  PPPOE_PADT: 'PADT Before Connect', HALF_BRIDGE_IPV6: 'IPv6 Prefix Delegation', HALF_BRIDGE_DNS: 'DNS Server', HALF_BRIDGE_SUBNET: 'Routed IPv4 Prefix',
  HALF_BRIDGE_DHCP_MTU: 'DHCP Option 26 (MTU)', HALF_BRIDGE_LEASE: 'Lease Time', HALF_BRIDGE_RECONF: 'Use Reconfigure', OFFLOAD: 'Hardware Forwarding',
  LAN_MAC: 'UNI MAC Address', LAN_IP: 'IP Address', LAN_MASK: 'Subnet Mask', NEIGHBOR: 'Neighbor Discovery (MNDP, LLDP)', LAN_GATEWAY: 'Default Gateway', LAN_DNS: 'DNS Server', NTP: 'NTP Client', NTP_SERVER: 'NTP Server', TIMEZONE: 'Time Zone', TELNET: 'Telnet', HOST_EEPROM: 'Host-side EEPROM', HOST_MODE: 'SerDes', HOST_PAUSE: 'Flow Control (Tx)',
  ONT_VENDOR: 'Vendor ID', ONT_MODEL: 'ONU Model', ONT_SWVER1: 'Software Version 1', ONT_SWVER2: 'Software Version 2', ONT_HWVER: 'Hardware Version',
  ONT_OMCC: 'OMCC Version', ONT_TRAFFIC: 'Traffic Management', UNI_PORT: 'UNI Port', UNI_FIRST: 'UNI Precedence', OMCI_REBOOT: 'OMCI Reboot', OLT_SW_DOWNLOAD: 'Software Download', OMCI_UNI_LOCK: 'UNI Lock', OMCI_TCONT_ALLOC_UNSET: 'Unset Alloc-ID', OMCI_VEIP: 'VEIP', OMCI_VEIP_SLOT_ID: 'VEIP Slot ID', OMCI_PRIVATE_ME: 'Private ME', OMCI_POTS_SLOT_ID: 'POTS Slot ID',
  GPON_KEEP_DISABLE: 'Keep Disable State', GPON_DYING_GASP: 'Dying Gasp', GPON_MCAST_DROP: 'Discard Multicast', BOSA_LASER_UNVERIFIED: 'Unverified BOSA Laser', OMCI_FAKE_OK: 'OMCI Fake OK', OMCI_OLT: 'OLT Type', VLAN_PBIT: 'Upstream P-bit', OMCI_FWDOP: 'Forward Operation', GPON_SN: 'GPON Serial Number', GPON_PLOAM_PASSWD: 'PLOAM Password / SLID',
  LOID: 'LOID', LOID_PASSWD: 'LOID Password' };
/* Class and attribute of G.988 that has the value */
const ME = { GPON_SN: 'ME 256, 3', LOID: 'ME 256, 10', LOID_PASSWD: 'ME 256, 11', ONT_VENDOR: 'ME 256, 1', ONT_MODEL: 'ME 257, 1', ONT_SWVER1: 'ME 7/0, 1', ONT_SWVER2: 'ME 7/1, 1',
  ONT_HWVER: 'ME 256, 2', ONT_OMCC: 'ME 257, 2', ONT_TRAFFIC: 'ME 256, 4', ONT_LAN: 'ME 5, 1', UNI_PORT: 'ME 11, 47', UNI_FIRST: 'ME 329, 11, 84' };
const omcc = v => `0x${(+v).toString(16).toUpperCase()} (${v})`;
const TRAFFIC = { 0: 'Priority Controlled', 1: 'Rate Controlled', 2: 'Rate & Priority Controlled' };
const NAME = { HALF_BRIDGE: { on: 'Yes', off: 'No' }, HOST_MODE: { auto: 'Auto', 1: '1000BASE-X, 1G', 4: 'HiSGMII, 2.5G', 6: '2500BASE-X, 2.5G', 8: 'HiSGMII, 2.5G, locked' }, UNI_PORT: { auto: 'Auto', 1: 'LAN1', 2: 'LAN2', 3: 'LAN3', 4: 'LAN4' }, OMCI_OLT: { auto: 'Auto', huawei: 'Huawei', other: 'Other' }, OMCI_REBOOT: { off: 'Reject', on: 'Accept', ack: 'Acknowledge only' }, OLT_SW_DOWNLOAD: { accept: 'Accept, keep a copy in RAM', reject: 'Reject' },
  OMCI_TCONT_ALLOC_UNSET: { unassigned: 'Unassigned (0x00FF)', ploam: 'PLOAM' }, OMCI_VEIP: { auto: 'Auto' }, UNI_FIRST: { veip: 'VEIP (VEIP > PPTP > ME 84)', pptp: 'PPTP (PPTP > VEIP > ME 84)' },
  PPPOE_MTU: { 1492: '1492', 1500: '1500 (fallback 1492)' }, PPPOE_IGNORE_MAX_PAYLOAD: { off: 'Disable', ipv4: 'IPv4', both: 'IPv4 + IPv6' }, HALF_BRIDGE_LEASE: { 300: '5 min', 600: '10 min', 1800: '30 min', 3600: '1 h' }, ONT_TRAFFIC: TRAFFIC,
  ONT_LAN: { 1: '1 ETH', 2: '2 ETH', 3: '3 ETH', 4: '4 ETH' }, ONT_POTS: { 0: 'No POTS', 1: '1 POTS', 2: '2 POTS' }, ONT_VEIP: { on: 'VEIP', off: 'No VEIP' } };
const nameOf = (key, v) => key === 'ONT_OMCC' ? omcc(v) : NAME[key]?.[v] || { on: 'Enable', off: 'Disable' }[v] || v;

/* The input of a setting. A changed value goes to the save bar */
function control(s, more = {}) {
  const old = s.kind === 'secret' ? '' : s.value, attrs = { id: 'f-' + s.key, 'aria-label': LABEL[s.key] || s.key };
  const input = s.kind === 'choice' ? el('select', { ...attrs, class: more.class }, s.choices.split('|').map(c => el('option', { value: c, selected: c === old }, nameOf(s.key, c)))) :
    el('input', { ...attrs, value: old, autocomplete: s.kind === 'secret' ? 'new-password' : 'off', type: s.kind === 'secret' ? 'password' : 'text', spellcheck: 'false',
      inputmode: s.kind === 'number' ? 'numeric' : null, placeholder: more.placeholder ?? (s.kind === 'secret' ? (s.set ? '(configured)' : '(not configured)') : null) });
  input.addEventListener('input', () => {
    const differs = input.value !== old;
    input.closest('.field')?.classList.toggle('changed', differs);
    change(s, differs ? input.value : undefined);
  });
  return input;
}
const put = (input, value) => { input.value = value; input.dispatchEvent(new Event('input')); };

const line = (key, help, ...inputs) => el('div', { class: 'field' }, el('label', { for: inputs[0].id }, LABEL[key] || key),
  el('div', { class: 'row' }, inputs, ME[key] && el('span', { class: 'me' }, ME[key])), help && el('small', {}, help));
const field = (s, more = {}) => line(s.key, s.help + '.', control(s, more), ...(more.after || []));

async function settings() {
  const j = await api('settings');
  return { by: Object.fromEntries(j.settings.map(s => [s.key, s])), onts: j.onts };
}

export async function halfBridge(page) {
  const [{ by }, v] = await Promise.all([settings(), api('vlans').catch(() => null)]);
  const servers = new Map((v?.scan.results || []).filter(r => r.answer === 'server').map(r => [r.vid, r.name]));
  /* The servers that the discovery found, beside the VLAN. A click takes the VLAN */
  const tags = [...servers].map(([vid, name]) => el('button', { type: 'button', class: 'chip good', title: 'Discovered AC', onclick: () => put(document.getElementById('f-PPPOE_VLAN'), String(vid)) }, `${vid}: ${name || 'PPPoE AC'}`));
  const all = (...keys) => keys.map(k => field(by[k], k === 'PPPOE_VLAN' ? { after: tags } : k === 'HALF_BRIDGE_SUBNET' ? { placeholder: 'A.B.C.D/29' } : {}));
  page.append(...head('PPPoE Half-Bridge', 'This page is used to configure the PPPoE Half-Bridge. The device terminates PPPoE and assigns the WAN IP address to the router by DHCP.'),
    card('PPPoE Settings', all('HALF_BRIDGE', 'PPPOE_VLAN', 'PPPOE_USER', 'PPPOE_PASSWORD', 'PPPOE_MTU', 'PPPOE_IGNORE_MAX_PAYLOAD', 'PPPOE_PADT')),
    card('Router Settings', all('HALF_BRIDGE_SUBNET', 'HALF_BRIDGE_LEASE', 'HALF_BRIDGE_DHCP_MTU', 'HALF_BRIDGE_RECONF', 'HALF_BRIDGE_DNS', 'HALF_BRIDGE_IPV6', 'OFFLOAD')),
    el('p', { class: 'mute' }, `Management address when enabled: ${by.LAN_IP.value}, 198.51.100.1. `, el('a', { href: '#session' }, 'Status')),
    el('p', { class: 'mute' }, 'PPPoE Half-Bridge, Open PON Foundation'));
  /* It has an effect with MTU 1500 only */
  const mtu = page.querySelector('#f-PPPOE_MTU'), ignore = page.querySelector('#f-PPPOE_IGNORE_MAX_PAYLOAD');
  const usable = () => { ignore.disabled = mtu.value !== '1500'; };
  mtu.addEventListener('input', () => { usable(); if (ignore.disabled) put(ignore, 'off'); });
  usable();
}

const EEPROM = { on: 'Active', off: 'Disabled', waiting: 'Waiting for module', failed: 'Failed' };
export async function host(page) {
  const [{ by }, st] = await Promise.all([settings(), api('status')]);
  page.append(...head('LAN Port', 'This page is used to configure the LAN interface and the LAN port of the device.'),
    card('LAN', field(by.LAN_MAC, { placeholder: st.ont.mac }), field(by.LAN_IP), field(by.LAN_MASK), field(by.HOST_EEPROM, { after: st.host.eeprom ? [el('span', { class: 'chip ' + (st.host.eeprom === 'on' ? 'good' : '') }, EEPROM[st.host.eeprom] || st.host.eeprom)] : [] })),
    card('Ports', field(by.HOST_MODE), field(by.HOST_PAUSE)));
}

/* Up to 10 characters go to the OLT as they are, 20 hex digits as their 10 bytes */
const formatOf = v => !v ? 'Factory value' : /^[0-9a-fA-F]{20}$/.test(v) ? 'HEX, 10 bytes' : v.length <= 10 ? `ASCII, ${v.length} characters` : 'Invalid length';
/* ---- Route: for the device itself */
function staticRoutes(s) {
  const list = (s.value || '').split(',').filter(Boolean).map(r => { const at = r.indexOf(':'); return [r.slice(0, at), r.slice(at + 1)]; }), body = el('tbody'), error = el('p', { class: 'bad' });
  const save = () => { const v = list.map(r => r.join(':')).join(','); change(s, v === (s.value || '') ? undefined : v); };
  const show = () => body.replaceChildren(...(list.length ? list.map((r, i) => el('tr', {}, el('td', {}, r[0]), el('td', {}, r[1]), el('td', {}, el('button', { type: 'button', onclick: () => { list.splice(i, 1); show(); save(); } }, 'Delete')))) :
    [el('tr', {}, el('td', { colspan: 3 }, 'No static route.'))]));
  const net = el('input', { placeholder: '10.0.0.0/8', 'aria-label': 'Destination', size: 18 }), gw = el('input', { placeholder: '192.168.1.254', 'aria-label': 'Gateway', size: 15 });
  const add = el('button', { type: 'button', onclick: () => {
    const a = net.value.trim(), b = gw.value.trim(), ip = /^(\d{1,3}\.){3}\d{1,3}$/;
    error.textContent = !/^(\d{1,3}\.){3}\d{1,3}\/\d{1,2}$/.test(a) ? 'Invalid destination, A.B.C.D/N required.' : !ip.test(b) ? 'Invalid gateway.' : list.length >= 8 ? 'Max. 8 routes.' : list.some(r => r[0] === a) ? 'Duplicate destination.' : '';
    if (error.textContent) return;
    list.push([a, b]);
    net.value = gw.value = '';
    show(); save();
  } }, 'Add');
  show();
  return card('Static Route', el('div', { class: 'scroll' }, el('table', {}, el('thead', {}, el('tr', {}, ['Destination', 'Gateway', ''].map(t => el('th', {}, t)))), body)), el('p', { class: 'row' }, net, ' ', gw, ' ', add), error);
}

export async function route(page) {
  const [{ by }, j] = await Promise.all([settings(), api('route')]);
  page.append(...head('Route', 'This page is used to configure the routes of the device itself. Traffic of the router and of the VLANs is not affected.'),
    card('Gateway', field(by.LAN_GATEWAY, { placeholder: 'None' }), field(by.LAN_DNS, { placeholder: 'None' })), staticRoutes(by.LAN_ROUTES),
    card('Routing Table', el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, ['Destination', 'Gateway', 'Interface'].map(t => el('th', {}, t))),
      j.routes.map(([net, len, gw, dev]) => el('tr', {}, el('td', {}, len ? `${net}/${len}` : 'default'), el('td', {}, gw || 'On-link'), el('td', {}, dev)))))));
}

/* ---- Time */
export async function clock(page) {
  const { by } = await settings(), box = el('div');
  const read = async () => {
    const t = (await api('status')).time;
    box.replaceChildren(rows([['System Time', t.now ? `${t.now} (UTC${t.zone})` : 'Not synchronized', t.now ? '' : 'warn'], ['State', !t.ntp ? 'Disabled' : t.server ? 'Synchronized' : 'No reply from server', !t.ntp ? '' : t.server ? 'good' : 'warn'],
      t.server && ['Server', t.server], t.server && ['Stratum', t.stratum], t.server && ['Last Offset', Math.abs(t.offset_ms) > 1e9 ? 'Initial synchronization' : `${t.offset_ms} ms`], t.server && ['Last Reply', `${time(t.age)} ago`]]));
  };
  await read();
  page.append(...head('Time / NTP', 'This page is used to configure the system time and the NTP client.'), card('Status', box),
    card('NTP', field(by.NTP), field(by.NTP_SERVER), field(by.TIMEZONE)),
    el('p', { class: 'mute' }, 'The NTP server is reached through the default gateway, refer to ', el('a', { href: '#route' }, 'Route'), '. In PPPoE Half-Bridge mode the router is used as NTP server when no other server replies.'));
  return every(5, read);
}

export async function auth(page) {
  const [{ by }, st] = await Promise.all([settings(), api('status')]), chip = el('span', { class: 'chip' }, formatOf(by.GPON_PLOAM_PASSWD.value));
  const ploam = field(by.GPON_PLOAM_PASSWD, { after: [chip] });
  ploam.querySelector('input').addEventListener('input', ev => { chip.textContent = formatOf(ev.target.value); });
  page.append(...head('ONT Authentication', 'This page is used to configure the ONU authentication: serial number, PLOAM password (SLID) and LOID.'), ...tabs([
    ['SN / PLOAM', card(null, field(by.GPON_SN, { placeholder: st.ont.serial }), ploam)],
    ['LOID', card(null, field(by.LOID), field(by.LOID_PASSWD))]]));
}

/* ---- ONT Identity */
/* What omcid adds for a vendor: presets/vendor-me.tsv */
const PRIVATE = { HWTC: 'Huawei private ME: 350, 353, 367, 370, 373, 377, 65408-65531', ZTEG: 'ZTE private ME: 240-254, 65282-65531', CWTC: 'Skyworth private ME: 255, 351, 65427-65531' };
const cards = o => [`${o.lan} ETH`, o.pots ? `${o.pots} POTS` : null, o.hgu ? 'VEIP' : null].filter(Boolean).join(', ');

function pickOnt(onts, now, done) {
  const body = el('tbody'), find = el('input', { type: 'search', placeholder: 'Search: vendor, model, version, ISP', 'aria-label': 'Search' });
  const d = el('dialog', { 'aria-label': 'Device Emulation' });
  const take = o => { d.close(); done(o); };
  const row = (o, cells) => el('tr', { class: o.name === now ? 'on' : null, onclick: () => take(o) }, el('td', {}, el('button', { type: 'button' }, cells[0])), cells.slice(1).map(c => el('td', {}, c)));
  const list = () => {
    const words = find.value.toLowerCase().split(/\s+/).filter(Boolean);
    const some = onts.filter(o => { const t = [o.label, o.vendor, o.model, o.sw1, o.isp].join(' ').toLowerCase(); return words.every(w => t.includes(w)); });
    some.sort((a, b) => a.vendor.localeCompare(b.vendor) || a.label.localeCompare(b.label) || a.sw1.localeCompare(b.sw1));
    body.replaceChildren(row({ name: 'custom' }, ['Custom', '-', '-', '-', '-']), ...some.map(o => row(o, [o.label, o.vendor, o.sw1, cards(o), o.isp || '-'])));
  };
  find.addEventListener('input', list);
  list();
  d.append(el('h2', {}, 'Device Emulation'), el('div', { class: 'row' }, find, el('button', { type: 'button', onclick: () => d.close() }, 'Close')),
    el('div', { class: 'picks' }, el('table', {}, el('thead', {}, el('tr', {}, ['Device', 'Vendor', 'Software', 'UNI Cards', 'ISP'].map(t => el('th', {}, t)))), body)));
  d.addEventListener('close', () => d.remove());
  document.body.append(d);
  d.showModal();
  body.querySelector('.on')?.scrollIntoView({ block: 'center' });
}

export async function ont(page) {
  const { by, onts } = await settings(), KEYS = ['ONT_VENDOR', 'ONT_MODEL', 'ONT_SWVER1', 'ONT_SWVER2', 'ONT_HWVER', 'ONT_OMCC', 'ONT_TRAFFIC'], UNI = ['ONT_LAN', 'ONT_POTS', 'ONT_VEIP'];
  const saved = by.ONT_PRESET.value, box = el('div'), name = el('input', { id: 'f-ONT_PRESET', readonly: true });
  const valuesOf = o => ({ ONT_VENDOR: o.vendor, ONT_MODEL: o.model, ONT_SWVER1: o.sw1, ONT_SWVER2: o.sw2, ONT_HWVER: o.hw, ONT_OMCC: String(o.omcc), ONT_TRAFFIC: String(o.traffic),
    ONT_LAN: String(o.lan), ONT_POTS: String(o.pots), ONT_VEIP: o.hgu ? 'on' : 'off' });
  let now = saved, last = onts.find(o => o.name === saved);
  const show = () => {
    const o = onts.find(x => x.name === now), help = v => PRIVATE[v] ? PRIVATE[v] + '.' : 'No private ME.';
    name.value = o ? `${o.label} (${o.sw1})` : 'Custom';
    if (o) {
      last = o;
      [...KEYS, ...UNI].forEach(k => change(by[k]));
      const v = valuesOf(o), fixed = (k, t) => el('input', { id: 'f-' + k, value: t, readonly: true });
      box.replaceChildren(...KEYS.map(k => line(k, k === 'ONT_VENDOR' ? help(v[k]) : null, fixed(k, nameOf(k, v[k])))), line('ONT_LAN', null, fixed('ONT_LAN', cards(o))));
    } else {
      const inputs = Object.fromEntries([...KEYS, ...UNI].map(k => [k, control(by[k], { class: UNI.includes(k) ? 'short' : null })])), private_ = el('small', {}, help(inputs.ONT_VENDOR.value));
      inputs.ONT_VENDOR.addEventListener('input', () => { private_.textContent = help(inputs.ONT_VENDOR.value); });
      const vendor = line('ONT_VENDOR', null, inputs.ONT_VENDOR);
      vendor.append(private_);
      box.replaceChildren(vendor, ...KEYS.slice(1).map(k => line(k, by[k].help + '.', inputs[k])), line('ONT_LAN', by.ONT_LAN.help + '.', ...UNI.map(k => inputs[k])));
      /* From another ONT to custom: its values are the start */
      if (saved !== 'custom' && last) for (const [k, v] of Object.entries(valuesOf(last))) put(inputs[k], v);
    }
    box.querySelector('label[for=f-ONT_LAN]').textContent = 'UNI Cards';
  };
  const select = el('button', { type: 'button', onclick: () => pickOnt(onts, now, o => { now = o.name; change(by.ONT_PRESET, now === saved ? undefined : now); show(); name.closest('.field').classList.toggle('changed', now !== saved); }) }, 'Select');
  show();
  page.append(...head('ONT Identity', 'This page is used to configure the ONT identity and the capabilities reported by OMCI.'),
    card(null, line('Device Emulation', by.ONT_PRESET.help + '.', name, select), box, field(by.UNI_PORT), field(by.UNI_FIRST)));
}

export async function system(page) {
  const old = el('input', { type: 'password', id: 'old', autocomplete: 'current-password' }), a = el('input', { type: 'password', id: 'new', autocomplete: 'new-password' }),
    b = el('input', { type: 'password', id: 'again', autocomplete: 'new-password' });
  const entry = (label, input, help) => el('div', { class: 'field' }, el('label', { for: input.id }, label), input, help && el('small', {}, help));
  const go = el('button', { class: 'danger', onclick: async () => {
    if (go.dataset.sure) {
      go.disabled = true;
      await api('reboot', {});
      note('reboot', 'Device is rebooting. Wait 30 s.', 'warn');
    } else { go.dataset.sure = '1'; go.textContent = 'Confirm Reboot'; }
  } }, 'Reboot');
  page.append(...head('Password / Reboot', 'This page is used to set the root password and to reboot the device.'),
    el('form', { class: 'card', onsubmit: async ev => {
      ev.preventDefault();
      if (a.value !== b.value) { note('pw', 'Password mismatch.', 'bad'); return; }
      try { await api('password', { old: old.value, new: a.value }); note('pw', 'Password changed.', 'good'); note('password'); ev.target.reset(); }
      catch (e) { note('pw', e.message, 'bad'); }
    } }, el('h2', {}, 'Password'), entry('Old Password', old, 'Leave empty if not set.'), entry('New Password', a, '8-64 characters.'), entry('Confirm Password', b), el('button', { class: 'main' }, 'Apply Changes')),
    card('Reboot', el('p', {}, 'WAN interruption until ONU state O5.'), go));
  return () => note('pw');
}

/* Class 84, G.988 9.3.11: what a port does with a frame, tagged and untagged. Codes with the same effect are left out */
const FWDOP = [[0x00, 'Tagged: all, untagged: forward'], [0x01, 'Tagged: discard, untagged: forward'], [0x02, 'Tagged: all, untagged: discard'],
  [0x0f, 'Tagged: VLAN list, untagged: forward'], [0x10, 'Tagged: VLAN list, untagged: discard'], [0x11, 'Tagged: P-bit list, untagged: forward'],
  [0x12, 'Tagged: P-bit list, untagged: discard'], [0x13, 'Tagged: VLAN and P-bit list, untagged: forward'], [0x14, 'Tagged: VLAN and P-bit list, untagged: discard']];
const hex2 = n => '0x' + n.toString(16).padStart(2, '0');

function forwardOperation(s, mib) {
  const set = new Map((s.value || '').split(',').filter(Boolean).map(x => x.split(':').map(Number)));
  const list = mib.of(84), rest = [...set.keys()].filter(id => !list.some(e => e.id === id));
  const save = () => {
    const v = [...set].map(([id, op]) => `${hex4(id)}:${hex2(op)}`).join(',');
    change(s, v === (s.value || '') ? undefined : v);
  };
  const pick = id => {
    const p = el('select', { 'aria-label': `Forward operation of ${hex4(id)}`, onchange: () => { if (p.value === '') set.delete(id); else set.set(id, +p.value); save(); } },
      el('option', { value: '' }, 'As provisioned by OLT'), FWDOP.map(([op, text]) => el('option', { value: op }, `${hex2(op)}  ${text}`)));
    if (set.has(id) && !FWDOP.some(([op]) => op === set.get(id))) p.append(el('option', { value: set.get(id) }, hex2(set.get(id))));
    p.value = set.has(id) ? String(set.get(id)) : '';
    return p;
  };
  return card('VLAN Forward Operation (ME 84)', el('p', { class: 'mute' }, s.help + '. The value reported to the OLT is not changed. No reboot required.'),
    list.length + rest.length ? el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, ['ME 84', 'VLAN ID', 'OLT', 'In use'].map(t => el('th', {}, t))),
      list.map(e => el('tr', {}, el('td', {}, hex4(e.id)), el('td', {}, filterVlans(mib, e.id).join(', ') || '-'), el('td', {}, hex2(Mib.num(e, 2))), el('td', {}, pick(e.id)))),
      rest.map(id => el('tr', {}, el('td', {}, hex4(id)), el('td', {}, 'Not provisioned'), el('td', {}, '-'), el('td', {}, pick(id)))))) : el('p', {}, 'No VLAN filter provisioned by the OLT.'));
}

/* One row for each VLAN of the OLT, and for each one that has a value and is not there now */
function upstreamPbit(s, j) {
  const set = new Map((s.value || '').split(',').filter(Boolean).map(x => x.split(':').map(Number))), body = el('tbody');
  const live = new Map(j.marks.filter(([, , from]) => from !== 'setting').map(([vid, pri, from]) => [vid, `Auto (${pri}, ${from})`]));
  const save = () => {
    const v = [...set].sort(([a], [b]) => a - b).map(([vid, p]) => `${vid}:${p}`).join(',');
    change(s, v === (s.value || '') ? undefined : v);
  };
  const list = () => {
    const vids = [...new Set([...j.vlans.map(v => v.vid), ...set.keys()])].sort((a, b) => a - b);
    body.replaceChildren(...vids.map(vid => {
      const session = vid === j.half_bridge_vlan;
      const p = el('select', { 'aria-label': `P-bit of VLAN ${vid}`, disabled: session, onchange: () => { if (p.value === '') set.delete(vid); else set.set(vid, +p.value); save(); } },
        el('option', { value: '' }, live.get(vid) || 'Auto (as sent by router)'), [0, 1, 2, 3, 4, 5, 6, 7].map(n => el('option', { value: n }, String(n))));
      p.value = set.has(vid) ? String(set.get(vid)) : '';
      return el('tr', {}, el('td', {}, vid), el('td', {}, p), el('td', {}, session ? 'PPPoE Half-Bridge session, 0' : j.vlans.some(v => v.vid === vid) ? 'Provisioned by OLT' : 'Not provisioned'));
    }));
  };
  const more = el('input', { inputmode: 'numeric', placeholder: 'VLAN ID', 'aria-label': 'VLAN ID', size: 8 });
  const add = el('button', { type: 'button', onclick: () => {
    const vid = +more.value;
    if (!/^\d+$/.test(more.value) || vid < 1 || vid > 4094 || set.size >= 8) return;
    if (!set.has(vid)) set.set(vid, 0);
    more.value = '';
    list(); save();
  } }, 'Add');
  list();
  return card('Upstream P-bit (802.1p)', el('p', { class: 'mute' }, 'Priority of upstream frames per VLAN, set by the device. Auto: value of the OLT or of a known ISP, else as sent by the router.'),
    el('div', { class: 'scroll' }, el('table', {}, el('thead', {}, el('tr', {}, ['VLAN ID', 'P-bit', 'State'].map(t => el('th', {}, t)))), body)), el('p', { class: 'row' }, more, ' ', add));
}

export async function advanced(page) {
  const lan = await settings();
  if (!lan.by.OMCI_FAKE_OK) {	/* the image for a release */
    page.append(...head('Advanced', 'This page is used to configure the LAN discovery.'), card('LAN Discovery', field(lan.by.NEIGHBOR)));
    return;
  }
  const [{ by }, m, j] = await Promise.all([settings(), api('mib').catch(() => ({ entities: [] })), api('vlans')]);
  page.append(...head('Advanced', 'This page is used to configure the OMCI and GPON compatibility, the upstream P-bit and the LAN discovery.'),
    card('OMCI', ...['OMCI_FAKE_OK', 'OMCI_OLT', 'OMCI_REBOOT', 'OLT_SW_DOWNLOAD', 'OMCI_UNI_LOCK', 'OMCI_TCONT_ALLOC_UNSET'].map(k => field(by[k]))),
    card('OMCI Cards', field(by.OMCI_VEIP), field(by.OMCI_VEIP_SLOT_ID, { placeholder: '6' }), field(by.OMCI_PRIVATE_ME), field(by.OMCI_POTS_SLOT_ID, { placeholder: '2' })),
    card('GPON', field(by.GPON_KEEP_DISABLE), field(by.GPON_DYING_GASP), field(by.GPON_MCAST_DROP), by.BOSA_LASER_UNVERIFIED && field(by.BOSA_LASER_UNVERIFIED)),
    upstreamPbit(by.VLAN_PBIT, j),
    forwardOperation(by.OMCI_FWDOP, new Mib(m.entities)),
    card('LAN Discovery', field(by.NEIGHBOR)), ...(by.TELNET ? [card('Remote Access', field(by.TELNET))] : []));
}
