// SPDX-License-Identifier: GPL-2.0-only
/* The pages with settings. Each field is made from the table of the unit, /api/settings. */
import { api, card, change, el, head, note } from './app.js';

const HALF = ['HALF_BRIDGE', 'PPPOE_VLAN', 'PPPOE_USER', 'PPPOE_PASSWORD'];
const LABEL = { HALF_BRIDGE: 'Enable', PPPOE_VLAN: 'VLAN ID', PPPOE_USER: 'User Name', PPPOE_PASSWORD: 'Password', PPPOE_MTU: 'MTU',
  PPPOE_PADT: 'PADT Before Connect', HALF_BRIDGE_IPV6: 'IPv6 Prefix Delegation', HALF_BRIDGE_DNS: 'DNS Server', OFFLOAD: 'Hardware Forwarding', HOST_MODE: 'SerDes Mode', HOST_PAUSE: 'Flow Control (Tx PAUSE)',
  ONT_PRESET: 'ONT Preset', UNI_FIRST: 'UNI Precedence', OMCI_REBOOT: 'OMCI Reboot', GPON_SN: 'GPON Serial Number', GPON_PLOAM_PASSWD: 'PLOAM Password' };
const NAME = { HOST_MODE: { auto: 'Auto', 1: '1000BASE-X, 1G', 4: 'HiSGMII, 2.5G', 6: '2500BASE-X, 2.5G', 8: 'HiSGMII, 2.5G, locked' }, UNI_FIRST: { veip: 'VEIP', pptp: 'PPTP' }, PPPOE_MTU: { 1500: '1500 (fallback 1492)', 1492: '1492' } };

function field(s, onts, hints) {
  const id = 'f-' + s.key, old = s.kind === 'secret' ? '' : s.value;
  let input, list;
  if (s.kind === 'choice' || s.kind === 'ont') {
    const all = s.kind === 'ont' ? onts.map(o => [o.name, `${o.model} (${o.vendor}, ${o.hgu ? 'HGU' : 'SFU'})`]) :
      s.choices.split('|').map(c => [c, NAME[s.key]?.[c] || { on: 'Enable', off: 'Disable' }[c] || c]);
    input = el('select', { id }, all.map(([v, t]) => el('option', { value: v, selected: v === old }, t)));
  } else {
    input = el('input', { id, value: old, autocomplete: s.kind === 'secret' ? 'new-password' : 'off', type: s.kind === 'secret' ? 'password' : 'text',
      inputmode: s.kind === 'number' ? 'numeric' : null, placeholder: s.kind === 'secret' ? (s.set ? '(configured)' : '(not configured)') : null, spellcheck: 'false' });
    if (hints?.length) { list = el('datalist', { id: id + '-l' }, hints.map(([v, t]) => el('option', { value: v }, t))); input.setAttribute('list', id + '-l'); }
  }
  const box = el('div', { class: 'field' }, el('label', { for: id }, LABEL[s.key] || s.key), el('div', {}, input, list), el('small', {}, s.help + '.'));
  input.addEventListener('input', () => {
    const differs = input.value !== old;
    box.classList.toggle('changed', differs);
    change(s, differs ? input.value : undefined);
  });
  return box;
}

async function form(keys, hints) {
  const j = await api('settings'), by = Object.fromEntries(j.settings.map(s => [s.key, s]));
  return keys.map(k => field(by[k], j.onts, hints?.[k]));
}

export async function halfBridge(page) {
  const v = await api('vlans').catch(() => null);
  const servers = new Map((v?.scan.results || []).filter(r => r.answer === 'server').map(r => [r.vid, r.name]));
  const hints = (v?.vlans || []).map(x => [x.vid, servers.has(x.vid) ? `PPPoE AC ${servers.get(x.vid) || ''}` : 'OMCI']);
  hints.sort((a, b) => servers.has(b[0]) - servers.has(a[0]));
  const found = [...servers].map(([vid, name]) => el('span', { class: 'chip good' }, `VLAN ${vid}: ${name || 'PPPoE AC'}`));
  page.append(...head('PPPoE Half-Bridge', 'This page is used to configure the PPPoE Half-Bridge. The device terminates PPPoE and assigns the WAN IP address to the router by DHCP.'),
    card('PPPoE Settings', await form(HALF, { PPPOE_VLAN: hints }), found.length ? el('p', {}, 'Discovered AC: ', found) : null),
    card('Advanced Settings', await form(['PPPOE_MTU', 'HALF_BRIDGE_IPV6', 'HALF_BRIDGE_DNS', 'OFFLOAD', 'PPPOE_PADT'])),
    el('p', { class: 'mute' }, 'Management address when enabled: 192.168.1.1, 198.51.100.1'));
}

export async function host(page) {
  page.append(...head('LAN Port', 'This page is used to configure the LAN port SerDes.'), card(null, await form(['HOST_MODE', 'HOST_PAUSE'])));
}

export async function ont(page) {
  page.append(...head('ONT Identity', 'This page is used to configure the ONT identity reported by OMCI and PLOAM.'), card(null, await form(['ONT_PRESET', 'GPON_SN', 'GPON_PLOAM_PASSWD', 'UNI_FIRST', 'OMCI_REBOOT'])));
}

export async function system(page) {
  const old = el('input', { type: 'password', id: 'old', autocomplete: 'current-password' }), a = el('input', { type: 'password', id: 'new', autocomplete: 'new-password' }),
    b = el('input', { type: 'password', id: 'again', autocomplete: 'new-password' });
  const line = (label, input, help) => el('div', { class: 'field' }, el('label', { for: input.id }, label), input, help && el('small', {}, help));
  const go = el('button', { class: 'danger', onclick: async () => {
    if (go.dataset.sure) {
      go.disabled = true;
      await api('reboot', {});
      note('reboot', 'Device is rebooting. Wait 30 s.', 'warn');
    } else { go.dataset.sure = '1'; go.textContent = 'Confirm Reboot'; }
  } }, 'Reboot');
  page.append(...head('Password / Reboot', 'This page is used to set the root password (web, SSH) and to reboot the device.'),
    el('form', { class: 'card', onsubmit: async ev => {
      ev.preventDefault();
      if (a.value !== b.value) { note('pw', 'Password mismatch.', 'bad'); return; }
      try { await api('password', { old: old.value, new: a.value }); note('pw', 'Password changed.', 'good'); note('password'); ev.target.reset(); }
      catch (e) { note('pw', e.message, 'bad'); }
    } }, el('h2', {}, 'Password'), line('Old Password', old, 'Leave empty if not set.'), line('New Password', a, '8-64 characters.'), line('Confirm Password', b), el('button', { class: 'main' }, 'Apply Changes')),
    card('Reboot', el('p', {}, 'WAN service is interrupted until ONU state O5.'), go));
  return () => note('pw');
}
