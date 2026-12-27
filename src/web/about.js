// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* System > About, and the notice that the GPL asks for */
import { api, card, el, head, rows, tabs } from './app.js';

const PARTS = [
  ['Linux', 'GPL-2.0-only', 'https://www.kernel.org/', 'Kernel'],
  ['BusyBox', 'GPL-2.0-only', 'https://busybox.net/', 'Shell, system utilities'],
  ['uClibc-ng', 'LGPL-2.1-or-later', 'https://uclibc-ng.org/', 'C library'],
  ['Dropbear', 'MIT and others', 'https://matt.ucc.asn.au/dropbear/dropbear.html', 'SSH server'],
  ['ppp', 'BSD, GPL-2.0-or-later and others', 'https://github.com/ppp-project/ppp', 'PPPoE client'],
  ['iptables', 'GPL-2.0-or-later', 'https://www.netfilter.org/', 'Firewall'],
  ['PPPoE Half-Bridge', 'GPL-2.0-only', 'https://github.com/PururinCollective/pppoe-half-bridge', 'DHCPv4/DHCPv6 server (Open PON Foundation)'],
];
const link = (url, text) => el('a', { href: url, rel: 'noreferrer', target: '_blank' }, text);

export async function about(page) {
  const s = await api('status');
  page.append(...head('About', 'Open source firmware for Realtek RTL9602C (RTL9601D) GPON ONU.'),
    el('div', { class: 'cards' },
      card('Nijika Luna', rows([['Firmware', s.device.version], ['Kernel', s.device.kernel], ['Board', s.device.board?.toUpperCase()], ['License', el('a', { href: '#license' }, 'GPL-2.0-only')]]),
        el('p', { class: 'mute' }, 'Not affiliated with or supported by the device vendor, Realtek or any ISP.')),
      card('Credits', rows([
        ['Open PON Foundation', 'Anime4000. ONT presets, tools, web UI, years of RTL960x research, PPPoE Half-Bridge, Peter-PON (ONT database, vendor OMCI classes)'],
        ['ODI OSS', 'Andre Ziviani. Switch and GPON initialization, platform port'],
        ['openwrt-rtl960xc', 'alphaonex86. L34 engine reference'],
        ['luci-theme-footstrap', 'VizzleTF. UI design reference']]))),
    card('Third-Party Components', el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, ['Component', 'License', 'Function'].map(t => el('th', {}, t))),
      PARTS.map(([name, lic, url, what]) => el('tr', {}, el('td', {}, link(url, name)), el('td', {}, lic), el('td', {}, what)))))),
    '');
}

export async function license(page) {
  const text = async (name) => { const r = await fetch(name); return r.ok ? r.text() : name + ' not found'; };
  const [gpl, all] = await Promise.all([text('gpl-2.0.txt'), text('notice.txt')]);
  /* notice.txt: the notices of this firmware, then "======== <file>" and the text of each component */
  const [own, ...parts] = all.split(/^======== (?=\S)/m).map(p => p.trim());
  const files = parts.map(p => [p.slice(0, p.indexOf('\n')), p.slice(p.indexOf('\n')).trim()]);
  const pre = (t) => el('pre', { class: 'mono tall', tabindex: 0 }, t), shown = pre(files[0]?.[1] || '-');
  const pick = el('select', { 'aria-label': 'Component', onchange: () => { shown.textContent = files[pick.value][1]; shown.scrollTop = 0; } }, files.map(([n], i) => el('option', { value: i }, n)));
  page.append(...head('License / Notice', 'Nijika Luna is licensed under the GNU General Public License, version 2 only.'), ...tabs([
    ['License', el('div', {}, card('Terms', el('p', {}, 'Use, modification and redistribution are permitted under GPL-2.0. Redistribution requires these notices, the license text and the complete corresponding source code.'),
      el('p', {}, 'This program is distributed WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.')),
    card('Source Code', el('p', {}, 'The distributor of this image must supply the complete corresponding source code of all GPL and LGPL components, including patches and build scripts, or a written offer valid for three years (GPL-2.0 section 3).'),
      el('p', {}, 'Component versions: ', el('code', {}, '/etc/nijika-release'), '.')))],
    ['Notices', card(null, pre(own))],
    ['Component Licenses', card(null, el('p', {}, pick), shown)],
    ['GPL-2.0', card(null, pre(gpl))]]));
}
