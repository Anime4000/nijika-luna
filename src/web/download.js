// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* OLT Download: what the OLT sent to the ONT that this unit reports. It is not for this unit, only to look at or to
 * keep. voip.js shows what is in an XML or text file.
 */
import { api, card, el, every, head, rows } from './app.js';
import { size, sure } from './flash.js';

const KIND = { voip: 'VoIP profile (XML), not a firmware', xml: 'XML file, not a firmware', text: 'Text file, not a firmware', other: 'Firmware image or other file' };
const STATE = { receiving: ['In progress', ''], complete: ['Complete, CRC valid', 'good'], invalid: ['Invalid size or CRC', 'bad'], incomplete: ['Not complete', 'warn'] };
const WHY = { memory: 'not enough memory', write: 'write error', invalid: 'invalid size or CRC', incomplete: 'download not complete' };
const ago = s => s < 5400 ? `${Math.round(s / 60)} min` : `${(s / 3600).toFixed(1)} h`;

export async function page(page) {
  const box = el('div');
  let shown = '';
  const read = async () => {
    const i = await api('olt-image/state'), key = i ? [i.state, i.stored, i.crc, i.size].join() : 'none';
    if (key === shown) return;
    shown = key;
    if (!i) {
      box.replaceChildren(card('Received File', el('p', {}, 'No software download received from the OLT since the last reboot.')));
      return;
    }
    const [state, kind] = STATE[i.state] || ['-', ''], comes = i.state === 'receiving';
    box.replaceChildren(card('Received File', rows([['Type', KIND[i.kind] || '-'], ['State', state, kind], !comes && ['Received', `${ago(i.age)} ago`], ['Size', size(i.size)], i.state === 'complete' && ['CRC-32', i.crc]]),
      !comes && el('p', { class: 'mute' }, i.stored ? 'The copy is stored in RAM and is lost on reboot.' + (i.kind === 'voip' ? ' It can contain VoIP accounts.' : '') : `No copy stored: ${WHY[i.reason] || 'not available'}.`),
      !comes && el('p', { class: 'actions' }, i.stored && el('a', { class: 'button main', href: '/api/olt-image', download: '' }, `Download (${size(i.size)})`), ' ',
        sure(i.stored ? 'Delete Copy' : 'Clear', 'Confirm', async () => { await api('olt-image/delete', {}); await read(); }))));
    box.append(...[i.stored && await (await import('./voip.js')).contentCard(i)].filter(Boolean));
  };
  page.append(...head('OLT Download', 'This page shows the file sent by the OLT with OMCI software download. The file is for the emulated ONT. It is not installed.'), box);
  await read();
  return every(5, read);
}

/* For VLAN Status */
export async function notice() {
  const i = await api('olt-image/state').catch(() => null);
  if (!i) return null;
  const text = i.state === 'receiving' ? 'Software download by the OLT in progress.' : i.kind === 'voip' ? 'VoIP settings received from the OLT.' : 'Software download received from the OLT.';
  return el('div', { class: 'note', style: 'margin-bottom: 16px' }, el('span', {}, text), el('a', { href: '#oltdownload' }, 'OLT Download'));
}
