// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* The settings in an XML or text file that the OLT sent, for an ATA or an IP phone. The browser reads the file, not
 * the unit. The file is untrusted: DOMParser runs nothing, and all goes into the page as text.
 */
import { card, el, rows, tabs } from './app.js';

const MOST = 1 << 20;
const text = e => (e?.textContent || '').trim();
const all = (e, name) => [...e.getElementsByTagName('*')].filter(x => x.localName.toLowerCase() === name);
const first = (e, name) => all(e, name).map(text).find(Boolean) || '';

/* A VoIPProfile of Nokia has one part for each family of ONTs. dhcp: the ONT gets it by DHCP */
export function readProfile(doc) {
  return [...doc.documentElement.children].filter(p => all(p, 'subscriberdata').length).map(p => {
    const from = n => first(p, n), server = n => from(n) === 'dhcp' ? 'By DHCP (option 120)' : from(n);
    return { name: p.localName, server: [['SIP Domain', from('domainname')], ['Registrar', server('registraruri')], ['Registrar Route', server('registrarroute')], ['Outbound Proxy', server('outboundproxy')],
      ['SIP Port', all(p, 'transportprotocol').map(t => first(t, 'port')).find(Boolean)], ['Register Expires', from('register_period') && from('register_period') + ' s'],
      ['Codecs', [...new Set(all(p, 'codec').map(c => text(c).replace(/^audio\//, '')).filter(Boolean))].join(', ')], ['RTP Port', from('local-ports')], ['T.38 Fax', from('enable_t38')]],
    lines: all(p, 'subscriberdata').map(s => ({ id: +first(s, 'uniid'), rows: [['Address of Record', first(s, 'addressofrecord')], ['User Name', first(s, 'username')], ['Password', first(s, 'password'), true], ['Realm', first(s, 'realm')],
      ['Contact User', first(s, 'contacturiuser')], ['Digit Map', first(s, 'digitmap')]] })) };
  });
}

/* Any other file: each value whose name says that it is a server, an account or a port */
const NAMED = /proxy|server|registrar|domain|realm|user|passw|pwd|auth|account|sip|voip|phone|uri|url|port$/i, SECRET = /passw|pwd|secret/i;
export function readFields(doc, plain) {
  const found = [];
  const add = (name, value) => { value = (value || '').trim(); if (value && value.length <= 256 && NAMED.test(name) && found.length < 200) found.push([name, value, SECRET.test(name)]); };
  if (doc) {
    for (const e of doc.getElementsByTagName('*')) {
      const a = n => e.getAttribute(n);
      if (!e.children.length) add(e.parentElement ? `${e.parentElement.localName}/${e.localName}` : e.localName, text(e));
      if (a('Name') && a('Value')) add(a('Name'), a('Value'));	/* <Value Name="..." Value="..."/> */
      else for (const x of e.attributes) if (!x.name.startsWith('xmlns') && !x.name.startsWith('xsi:')) add(`${e.localName}/${x.name}`, x.value);
    }
  } else {
    for (const l of plain.split(/\r?\n/)) {
      const m = /^\s*([\w.\-[\]/ ]{1,80}?)\s*[=:]\s*(.*)$/.exec(l);
      if (m) add(m[1], m[2].replace(/^"(.*)"$/, '$1'));
    }
  }
  return found;
}

function secret(v) {
  const s = el('span', {}, '********'), b = el('button', { type: 'button', onclick: () => { const hide = s.textContent === v; s.textContent = hide ? '********' : v; b.textContent = hide ? 'Show' : 'Hide'; } }, 'Show');
  return el('span', {}, s, ' ', b);
}
const table = list => rows(list.map(([k, v, hidden]) => [k, !v ? 'Not set' : hidden ? secret(v) : v]));

/* The unit looked at the first bytes only. One control byte or no UTF-8 anywhere: binary, and nothing of it is shown */
export function readText(bytes) {
  if (bytes.some(b => (b < 32 && b !== 9 && b !== 10 && b !== 13) || b === 127)) return null;
  try { return new TextDecoder('utf-8', { fatal: true }).decode(bytes); } catch { return null; }
}

export async function contentCard(info) {
  if (!info?.stored || !['voip', 'xml', 'text'].includes(info.kind) || info.size > MOST) return null;
  const r = await fetch('/api/olt-image');
  if (!r.ok) return null;
  const plain = readText(new Uint8Array(await r.arrayBuffer()));
  if (plain === null) return card('File Content', el('p', {}, 'Binary file. The content is not shown.'));
  const xml = info.kind !== 'text' && new DOMParser().parseFromString(plain, 'application/xml');
  if (xml && xml.getElementsByTagName('parsererror').length) return card('File Content', el('p', {}, 'Invalid XML. Use Download.'));
  const profiles = info.kind === 'voip' ? readProfile(xml) : [];
  if (profiles.length)
    return card('VoIP Settings', el('p', { class: 'mute' }, 'SIP settings of the file, for an ATA or IP phone behind this device. Not used by this device.'),
      ...tabs(profiles.map(p => [p.name, el('div', {}, table(p.server), p.lines.map(l => [el('h3', {}, l.id ? `POTS ${l.id & 255}` : 'Line'), table(l.rows.some(([k, v]) => k === 'User Name' && v) ? l.rows : [['Account', 'Not provisioned']])]))])),
      el('p', { class: 'warntext' }, 'A signed profile is usually the same for all subscribers. The account can be a sample of the vendor. The account of the subscriber is provisioned separately.'));
  const list = readFields(xml, plain);
  return card('File Content', el('p', { class: 'mute' }, 'Server, account and port values found in the file. Not used by this device.'), list.length ? table(list) : el('p', {}, 'No known setting found. Use Download.'));
}
