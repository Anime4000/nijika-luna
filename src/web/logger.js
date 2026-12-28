// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* PON Logger: the capture, the steps of the registration, the events. The model is the page of Peter-PON. */
import { api, card, el, head } from './app.js';

const PHASE = {
  baseline: ['Dark baseline', 'LOS. Connect the fiber after 5 min without light.', 'warn'],
  wait_fibre: ['Waiting for light', 'LOS. Connect the fiber.', 'warn'],
  ranging: ['Collecting, O5 not reached', 'Do not power off the device. Capture time: 20 min after light with O5, 5 min without O5.', 'warn'],
  o5_settling: ['Collecting, O5', 'Do not power off the device. Capture time: 20 min after light.', 'warn'],
  ready: ['Complete', 'Capture complete. Download the report.', 'good'],
  no_o5: ['Complete, O5 not reached', 'Capture complete. Download the report.', 'bad'],
};
const KINDS = { pon: 'ONU State', alarm: 'Alarm', ploam: 'PLOAM', omci: 'OMCI', optics: 'Optics', errors: 'Errors', bridge: 'Bridge', lan: 'LAN', pppoe: 'PPPoE', logger: 'Logger' };
const SHOWN = 600;
const span = ms => { const s = Math.max(0, Math.round(ms / 1000)); return s < 60 ? `${s} s` : `${Math.floor(s / 60)} min ${String(s % 60).padStart(2, '0')} s`; };

/* [step, state, text]. state: good, bad, or empty for not known yet */
function steps(st, vl, cap, events) {
  const pon = st.pon, n = +(pon.state || 'O0').slice(1), lit = pon.los === 0, high = Math.max(n === 6 ? 5 : n, cap?.highest || 0);
  const seen = (kind, what) => events.some(e => e.kind === kind && e.text.includes(what));
  const omci = seen('omci', 'result 0'), way = vl.vlans.length > 0 || vl.all_pass, b = st.half_bridge || {};
  const list = [
    ['Light', lit, pon.los == null ? 'PON not started.' : `${pon.rx_dbm == null ? 'No light' : pon.rx_dbm.toFixed(1) + ' dBm'}`, 'LOS. Check fiber, connector and wavelength.'],
    ['Downstream Frames', lit && high >= 2, 'O2. Downstream synchronized.', 'O1. No GPON frame. Check PON type and Rx power range.'],
    ['Overhead Parameters', high >= 3, 'O3. Upstream_Overhead received.', 'O2. No Upstream_Overhead received.'],
    ['Serial Number', high >= 4, 'O4. ONU-ID assigned.', 'O3. No Assign_ONU-ID received. Serial number not provisioned or no upstream signal at the OLT.'],
    ['Ranging', high >= 5, `O5${cap?.o5 ? `, ${span(cap.o5 - cap.light)} after light` : ''}.`, 'O4. No Ranging_Time received.'],
    ['OMCI', omci, 'MIB provisioned by OLT.', 'No OMCI provisioning. Check ONT identity and service profile.'],
    ['Service', way, vl.vlans.length ? `VLAN ${vl.vlans.map(v => v.vid).join(', ')}` : 'All VLANs pass.', 'No VLAN configured by OLT.'],
  ];
  if (b.on) list.push(['PPPoE', b.up, `Session established, VLAN ${vl.half_bridge_vlan}.`, `No session on VLAN ${vl.half_bridge_vlan}. Refer to the PPPoE events.`]);
  /* What comes after the first step that fails is not known */
  let open = true;
  return list.map(([name, ok, good, bad]) => {
    const state = ok && open ? 'good' : open ? 'bad' : '';
    if (!ok) open = false;
    return [name, state, state === 'good' ? good : state === 'bad' ? bad : '-'];
  });
}

export async function logger(page) {
  let last = 0, events = [], wait, closed = false;
  const off = new Set(), top = el('div', { class: 'above' }), rows = el('tbody'), count = el('span', { class: 'mute' });
  const find = el('input', { type: 'search', placeholder: 'Filter', 'aria-label': 'Filter', oninput: () => draw() });
  const hold = el('input', { type: 'checkbox', id: 'hold' });
  const chips = Object.entries(KINDS).map(([k, text]) => {
    const c = el('button', { class: 'chip on', 'aria-pressed': 'true', onclick: () => {
      if (off.has(k)) off.delete(k); else off.add(k);
      c.classList.toggle('on', !off.has(k));
      c.setAttribute('aria-pressed', String(!off.has(k)));
      draw();
    } }, text);
    return c;
  });
  const draw = () => {
    const t = find.value.trim().toLowerCase(), all = events.filter(e => !off.has(e.kind) && (!t || (e.kind + ' ' + e.text).toLowerCase().includes(t)));
    const cut = all.slice(-SHOWN).reverse();
    rows.replaceChildren(...cut.map(e => el('tr', { class: 'ev-' + (e.text.endsWith(' cleared') ? 'end' : e.kind) }, el('td', {}, (e.ms / 1000).toFixed(3)), el('td', {}, KINDS[e.kind] || e.kind), el('td', {}, e.text))));
    count.textContent = `${cut.length} of ${events.length} events, newest first`;
  };
  const read = async () => {
    try {
      const [cap, st, vl, r] = await Promise.all([api('capture'), api('status'), api('vlans'), fetch('/api/ponlog/' + last)]);
      if (closed) return;
      const text = r.ok ? await r.text() : '';
      for (const line of text.split('\n')) {
        const m = /^(\d+) (\d+)\.(\d+) (\S+) (.*)$/.exec(line);
        if (m && +m[1] > last) { last = +m[1]; events.push({ n: last, ms: +m[2] * 1000 + +m[3], kind: m[4], text: m[5] }); }
      }
      /* The sources come one after the other, the times tell the order */
      events.sort((a, b) => a.ms - b.ms || a.n - b.n);
      if (events.length > 6000) events = events.slice(-6000);
      const [name, help, kind] = PHASE[cap.phase] || ['Not running', 'Logger data not available.', 'bad'];
      const total = cap.o5 ? 1200000 : 300000, light = cap.attempt ? cap.now - cap.light : 0;
      top.replaceChildren(el('div', { class: 'cards' },
        card('Capture', el('p', {}, el('span', { class: 'dot ' + kind }, name)), el('p', { class: 'mute' }, help),
          el('dl', {}, [['Attempt', cap.attempt || '-'], ['Time since Light', cap.attempt ? span(light) : '-'], ['O5 after Light', cap.o5 ? span(cap.o5 - cap.light) : '-'],
            ['O5 Lost', cap.lost ?? '-'], ['Highest State', cap.highest ? 'O' + cap.highest : '-'], ['Dark Baseline', cap.baseline ? 'Yes' : 'No'],
            ['Recording', cap.recording == null ? '-' : cap.recording ? 'On' : 'Stopped'],
            ['Complete in', cap.ready_in ? span(cap.ready_in) : cap.attempt ? 'Complete' : '-']].map(([k, v]) => [el('dt', {}, k), el('dd', {}, String(v))])),
          cap.ready_in && el('div', { class: 'meter' }, el('i', { style: `width:${Math.min(100, 100 * light / total)}%` })),
          el('p', { class: 'actions' }, el('a', { class: 'button' + (cap.ready_in || !cap.attempt ? '' : ' main'), href: '/api/report', download: 'nijika-pon-report.txt' }, 'Download Report')),
          el('small', { class: 'mute' }, (cap.ready_in ? 'Capture not complete. ' : '') + 'Serial number, accounts and public IP addresses are masked. Events are cleared on reboot. '
            + 'Recording stops with a complete capture, or 1 h after light without O5. It starts again on loss of light or O5.')),
        card('Registration', el('table', {}, steps(st, vl, cap, events).map(([k, s, t]) => el('tr', {}, el('td', {}, el('span', { class: 'dot ' + s }, k)), el('td', {}, t)))))));
      if (!hold.checked && text) draw();
    } catch (e) { if (closed || e.message === 'signed out') return; }
    wait = setTimeout(read, 2000);
  };
  page.append(...head('PON Logger', 'This page shows the PON events since boot and is used to download the troubleshooting report.'), top,
    card('Events', el('div', { class: 'logbar' }, chips, find, el('label', { for: 'hold' }, hold, ' Pause')), el('p', {}, count),
      el('div', { class: 'scroll log' }, el('table', { class: 'events' }, el('thead', {}, el('tr', {}, ['Time (s)', 'Source', 'Event'].map(t => el('th', {}, t)))), rows))));
  await read();
  draw();
  return () => { closed = true; clearTimeout(wait); };
}
