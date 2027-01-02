// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* System > Developer Options, of the image for a release only. The agreement is in the U-Boot environment, docs/api.md */
import { api, card, el, head, limits, note, rows } from './app.js';

const RECORDED = 'Agreement has been recorded (factory reset never clears it).';

export async function page(page) {
  const box = el('div');
  const set = async form => {
    try {
      await api('developer', form);
      await limits();
      await read();
      note('developer', form.enabled === 'on' ? `${form.agree ? RECORDED + ' ' : ''}Developer Options enabled.` : 'Developer Options disabled. Telnet is stopped. Other settings that were changed stay in effect.', form.enabled === 'on' ? 'warn' : 'good');
    } catch (e) { note('developer', e.message, 'bad'); }
  };
  const read = async () => {
    const j = await api('developer'), agree = el('input', { type: 'checkbox', id: 'agree' });
    const enable = el('button', { class: 'danger', disabled: !j.agreed, onclick: async () => {
      enable.disabled = true;
      await set(j.agreed ? { enabled: 'on' } : { enabled: 'on', agree: 'yes' });
      enable.disabled = !j.agreed && !agree.checked;
    } }, 'Enable Developer Options');
    agree.addEventListener('change', () => { enable.disabled = !agree.checked; });
    box.replaceChildren(
      card('Status', rows([['Developer Options', j.enabled ? 'Enabled' : 'Disabled', j.enabled ? 'warn' : ''], ['Agreement', j.agreed ? 'Recorded' : 'Not recorded'],
        j.agreed && ['Agreement Date', j.agreed.date || 'Unknown (time was not synchronized)'], j.agreed && ['Agreement Firmware', j.agreed.version || '-']])),
      j.enabled ? card('Disable', el('p', {}, 'The pages and settings are hidden again and Telnet is stopped. Other settings that were changed stay in effect. The agreement stays recorded.'), el('button', { onclick: () => set({ enabled: 'off' }) }, 'Disable Developer Options')) :
        card('WARNING', el('ul', { class: 'steps warntext' }, [
          'Wrong settings can stop the PON service, make the device unreachable, or interrupt the service of all ONUs on the same PON port.',
          'A changed ONT identity can violate the contract with the ISP. The ISP can block the line.',
          'Telnet gives root access to the device and sends the password without encryption. Change the default password first.',
          'The agreement is written to the U-Boot environment of this device. It is permanent: a factory reset or a firmware update never clears it.'].map(t => el('li', {}, t))),
        j.agreed ? el('p', {}, RECORDED) : el('p', { class: 'row' }, agree, ' ', el('label', { for: 'agree' }, 'I take full responsibility for all changes made with Developer Options.')), enable));
  };
  page.append(...head('Developer Options', 'This page is used to enable the pages ONT Identity and Flash Layout, and the OMCI, GPON and Telnet settings on the page Advanced. The SSH login and the laser check are not affected.'), box);
  await read();
  return () => note('developer');
}
