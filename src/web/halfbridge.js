// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Status > PPPoE Half-Bridge: the session, what the router got, its leases */
import { api, card, el, every, head, rows } from './app.js';
import { forwarding, time } from './status.js';

const table = (heads, list, none) => list.length ? el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, heads.map(t => el('th', {}, t))), list.map(r => el('tr', {}, r.map(c => el('td', {}, c ?? '-')))))) : el('p', { class: 'mute' }, none);

export async function status(page) {
  const box = el('div');
  const read = async () => {
    const j = await api('halfbridge'), b = j.half_bridge, onOff = v => v ? 'Enable' : 'Disable';
    if (!b.on) { box.replaceChildren(card(null, el('p', {}, 'PPPoE Half-Bridge is disabled. '), el('a', { href: '#halfbridge' }, 'Configure'))); return; }
    const life = s => s > 0 ? time(s) : 'Expired';
    box.replaceChildren(el('div', { class: 'cards even' },
      card('PPPoE Session', rows([['State', b.up ? 'Connected' : 'Disconnected', b.up ? 'good' : 'bad'], ['Session Time', b.up ? time(b.seconds) : null], ['IP Address', b.address], ['Gateway', b.gateway], ['MTU / MRU', b.up ? `${b.mtu} / ${b.mru ?? '-'}` : null],
        ['DNS Server', b.dns], ['IPv6 Address', b.address6], ['IPv6 Prefix', b.prefix], ['IPv6 DNS Server', b.dns6], ['Forwarding', ...(b.up ? forwarding(b) : [null])]])),
      card('Router', rows([['Active Clients', String(new Set(j.leases.map(l => l.mac)).size)], ['Assignable Addresses', String(j.addresses)], ['Routed IPv4 Prefix', j.subnet && b.up && j.addresses < 2 ? j.subnet + ' (not in use, see log)' : j.subnet],
        ['Prefix per Router', b.prefix && j.part ? '/' + j.part : null], ['Lease Time', time(j.lease_time)], ['Use Reconfigure', onOff(j.reconfigure)]]))),
      card('DHCP Leases', table(['IP Address', 'MAC Address', 'Hostname', 'Expires', 'Type'], j.leases.map(l => [l.address, l.mac, l.host, life(l.seconds), l.static ? 'Static' : 'Dynamic']), 'No active lease.')),
      card('DHCPv6 Prefix Delegation', table(['Prefix', 'Router', 'DUID', 'Expires', 'Type'], j.prefixes.map(l => [l.prefix, l.router, l.duid, life(l.seconds), l.static ? 'Static' : 'Dynamic']), 'No active prefix.')));
  };
  page.append(...head('PPPoE Half-Bridge Status', 'This page shows the PPPoE session, the DHCP leases and the delegated prefixes.'), box);
  await read();
  return every(5, read);
}
