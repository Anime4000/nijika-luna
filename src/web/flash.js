// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Flash Layout and Firmware Update. /api/flash tells the slots and the state of a write. */
import { api, card, el, head, note } from './app.js';

const LABEL = { boot: 'U-Boot', env: 'env', env2: 'env2', config: 'config', k0: 'Kernel 0', r0: 'Rootfs 0', k1: 'Kernel 1', r1: 'Rootfs 1' };
const size = n => n < 1 << 20 ? `${Math.round(n / 1024)} KB` : `${(n / (1 << 20)).toFixed(2)} MB`;
const hex = n => '0x' + n.toString(16).padStart(6, '0');
const day = s => s ? new Date(s * 1000).toISOString().slice(0, 10) : '-';
const title = s => !s.valid ? 'No valid image' : s.version || 'Other firmware';

/* Two clicks: the second one within 5 s */
function sure(text, again, work, kind) {
  let t;
  const b = el('button', { class: kind || '', onclick: async () => {
    if (!t) {
      b.textContent = again;
      t = setTimeout(() => { t = 0; b.textContent = text; }, 5000);
      return;
    }
    clearTimeout(t);
    t = 0;
    b.textContent = text;
    b.disabled = true;
    try { await work(); } catch (e) { note('flash', e.message, 'bad'); b.disabled = false; }
  } }, text);
  return b;
}

/* After a restart: asks until the unit answers with a new start */
function restarted(slot) {
  const from = Date.now();
  let gone = false;
  note('flash', `Device is rebooting to slot ${slot}. Wait 60 s. The IP address may differ with other firmware.`, 'warn');
  const t = setInterval(async () => {
    if (Date.now() - from > 180000) { clearInterval(t); return; }
    try {
      await fetch('/api/session', { cache: 'no-store', signal: AbortSignal.timeout(2500) });
      if (gone) location.reload();
    } catch { gone = true; }
  }, 3000);
}

const switchTo = (j) => {
  const other = 1 - j.running, s = j.slots[other];
  return s?.valid && sure(`Switch to Slot ${other} and Reboot`, 'Confirm: WAN interruption', async () => { await api('flash/switch', {}); restarted(other); }, 'main');
};
const commit = (j, done) => sure(`Commit Slot ${j.running}`, `Confirm: boot slot ${j.running} by default`, async () => { await api('flash/commit', {}); note('flash', `Slot ${j.running} committed.`, 'good'); await done(); });
const badge = (text, kind) => el('span', { class: 'chip ' + kind }, text);

const bar = (used, room) => el('div', { class: 'meter', role: 'img', 'aria-label': `${size(used)} of ${size(room)}` }, el('i', { style: `width:${Math.min(100, 100 * used / room)}%` }));

function slotCard(j, s, done) {
  const runs = s.slot === j.running, committed = s.slot === j.committed;
  return el('section', { class: 'card' }, el('h2', {}, `Slot ${s.slot} `, runs && badge('Active', 'good'), committed && badge('Committed', 'on'), s.slot === j.next && badge('Next Boot', '')),
    el('dl', {}, [['Version', title(s)], ['Kernel', s.kernel || '-'], ['Build Date', day(s.date)]].map(([k, v]) => [el('dt', {}, k), el('dd', {}, v)]),
      el('dt', {}, 'Kernel Size'), el('dd', {}, s.valid ? `${size(s.kernel_size)} / ${size(s.kernel_room)}` : '-', s.valid && bar(s.kernel_size, s.kernel_room)),
      el('dt', {}, 'Rootfs Size'), el('dd', {}, s.rootfs_size ? `${size(s.rootfs_size)} / ${size(s.rootfs_room)}` : `- / ${size(s.rootfs_room)}`, s.rootfs_size > 0 && bar(s.rootfs_size, s.rootfs_room))),
    el('p', { class: 'actions' }, runs ? !committed && commit(j, done) : switchTo(j)));
}

const trialText = j => j.running !== j.committed && el('p', {}, `Slot ${j.running}: trial boot. Slot ${j.committed} is booted on next reboot. Commit slot ${j.running} to set it as default.`);

export async function layout(page) {
  const box = el('div');
  const read = async () => {
    const j = await api('flash'), total = j.partitions.reduce((n, p) => n + p.size, 0);
    const kind = n => /^[kr]\d$/.test(n) ? +n[1] === j.running ? 'run' : 'slot' : 'sys';
    box.replaceChildren(...[
      j.running !== j.committed && card('Trial Boot', trialText(j)),
      el('div', { class: 'cards' }, j.slots.map(s => slotCard(j, s, read))),
      card('Flash Layout', el('div', { class: 'scroll' }, el('div', { class: 'flashmap' }, j.partitions.map(p => el('div', { class: kind(p.name), style: `flex-grow:${p.size / total * 100}`, title: `${LABEL[p.name]}: ${size(p.size)} at ${hex(p.offset)}` }, el('strong', {}, LABEL[p.name]), el('span', {}, size(p.size)))))),
        el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, ['Partition', 'Offset', 'Size', 'Content'].map(t => el('th', {}, t))),
          j.partitions.map(p => el('tr', {}, el('td', {}, LABEL[p.name]), el('td', {}, hex(p.offset)), el('td', {}, size(p.size)), el('td', {}, CONTENT[p.name] || `Slot ${p.name[1]}`)))))),
      el('p', { class: 'mute' }, 'Switch: boot the other slot once, watchdog enabled. Committed slot: default slot, also booted after a failed trial boot. ', el('a', { href: '#firmware' }, 'Firmware Update'))].filter(Boolean));
  };
  page.append(...head('Flash Layout', 'This page shows the flash partitions and firmware slots and is used to select the boot slot.'), box);
  await read();
}
const CONTENT = { boot: 'Boot loader, write-protected', env: 'Boot loader environment', env2: 'Boot loader environment, second copy', config: 'Configuration, shared by both slots' };

/* What the OLT sent to the ONT that this unit reports. It is not for this unit: only to look at or to keep */
const KIND = { voip: 'VoIP profile (XML), not a firmware', xml: 'XML file, not a firmware', text: 'Text file, not a firmware', other: 'Firmware image or other file' };
const WHY = { memory: 'not enough memory', write: 'write error', invalid: 'invalid size or CRC', incomplete: 'download not complete' };
function oltImage(i, done) {
  if (!i) return null;
  const mb = size(i.size), at = i.age < 5400 ? `${Math.round(i.age / 60)} min` : `${(i.age / 3600).toFixed(1)} h`;
  if (i.state === 'receiving') return card('Software Download from OLT', el('p', {}, `Software download by the OLT in progress, ${mb}.`));
  const good = i.state === 'complete';
  return card('Software Download from OLT', el('dl', {}, [['Type', KIND[i.kind] || '-'], ['Received', `${at} ago`], ['Size', mb], ['CRC-32', good ? i.crc : '-'], ['State', good ? 'Complete, CRC valid' : i.state === 'invalid' ? 'Invalid size or CRC' : 'Not complete']].map(([k, v]) => [el('dt', {}, k), el('dd', {}, v)])),
    el('p', { class: 'mute' }, 'File for the emulated ONT. It is not installed and cannot be used by this device. ' + (i.kind === 'voip' ? 'It can contain VoIP accounts. ' : '') + (i.stored ? 'The copy is stored in RAM and is lost on reboot.' : good && !i.reason ? 'The copy was deleted.' : `No copy stored: ${WHY[i.reason] || '-'}.`)),
    el('p', { class: 'actions' }, i.stored && el('a', { class: 'button main', href: '/api/olt-image', download: '' }, `Download (${mb})`), ' ',
      sure(i.stored ? 'Delete Copy' : 'Clear', 'Confirm', async () => { await api('olt-image/delete', {}); note('olt'); await done(); })));
}

const STATE = { running: 'In progress', checked: 'Image valid', refused: 'Image refused', written: 'Write complete', failed: 'Write failed' };

export async function firmware(page) {
  const box = el('div'), content = el('div');
  let wait, since = 0, closed = false, shown = '';
  const follow = () => { since = Date.now(); wait = setTimeout(read, 700); };
  const read = async () => {
    let j;
    try { j = await api('flash'); } catch (e) { if (!closed && e.message !== 'signed out') wait = setTimeout(read, 2000); return; }
    if (closed) return;
    const other = 1 - j.running, s = j.slots[other], job = j.job;
    /* The job starts a moment after the answer */
    const busy = job.state === 'running' || (job.state === 'none' && Date.now() - since < 8000);
    const file = el('input', { type: 'file', id: 'image', accept: '.image,.tar', disabled: busy || !!j.refused });
    const up = el('button', { class: 'main', disabled: busy || !!j.refused, onclick: async () => {
      const f = file.files[0];
      if (!f) { note('flash', 'No file selected.', 'bad'); return; }
      if (f.size > 4 << 20) { note('flash', 'Invalid image size.', 'bad'); return; }
      up.disabled = file.disabled = true;
      note('flash');
      try {
        const r = await fetch('/api/firmware', { method: 'POST', headers: { 'X-Nijika': '1' }, body: f });
        const a = await r.json();
        if (!r.ok) throw new Error(a.error);
        follow();
      } catch (e) { note('flash', 'Upload failed: ' + e.message, 'bad'); up.disabled = file.disabled = false; }
    } }, 'Upload and Check');
    box.replaceChildren(...[
      card('Slots', el('div', { class: 'scroll' }, el('table', {}, el('tr', {}, ['Slot', 'Version', 'State'].map(t => el('th', {}, t))),
        j.slots.map(x => el('tr', {}, el('td', {}, x.slot), el('td', {}, title(x)), el('td', {}, x.slot === j.running && badge('Active', 'good'), x.slot === j.committed && badge('Committed', 'on'), x.slot === other && badge('Update Target', '')))))),
        el('p', { class: 'mute' }, el('a', { href: '#flash' }, 'Flash Layout'))),
      oltImage(j.olt_image, read), content,
      j.running !== j.committed && card('Not Available', trialText(j), el('p', {}, `Slot ${other} is committed and cannot be updated. Commit slot ${j.running} first.`), commit(j, read)),
      j.running === j.committed && card('Firmware Image', el('p', {}, `Target: slot ${other}. The running slot ${j.running} is not changed.`),
        s?.valid && !s.version && el('p', { class: 'warntext' }, `Slot ${other} contains other firmware, which will be overwritten.`),
        el('div', { class: 'field' }, el('label', { for: 'image' }, 'File'), file, el('small', {}, 'nijika-luna-...-m110.image')), up),
      (job.state !== 'none' || busy) && card(busy ? STATE.running : STATE[job.state], el('ul', { class: 'steps' }, job.lines.map(l => el('li', {}, l))),
        busy && el('p', { class: 'warntext' }, 'Do not power off the device.'),
        !busy && job.state === 'checked' && !j.refused && sure(`Write to Slot ${other}`, `Confirm: erase slot ${other}`, async () => { await api('flash/write', {}); follow(); }, 'danger'),
        !busy && job.state === 'written' && el('p', {}, `Slot ${other} is booted once as trial. Commit the slot after verification.`),
        !busy && job.state === 'written' && switchTo(j))].filter(Boolean));
    if (busy) wait = setTimeout(read, 1000);
    const key = j.olt_image?.stored ? j.olt_image.crc : '';
    if (key === shown) return;
    shown = key;
    content.replaceChildren(...[key && await (await import('./voip.js')).contentCard(j.olt_image)].filter(Boolean));
  };
  page.append(...head('Firmware Update', 'This page is used to upgrade the firmware in the inactive slot.'), box);
  await read();
  return () => { closed = true; clearTimeout(wait); };
}
