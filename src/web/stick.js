// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * The drawing of the stick with the light in and out, and the scale of the received light.
 *
 * From web/nj-device.js of rtl9601-nijika-ui, https://github.com/PururinCollective, commit 0d1bf12, by Anime4000,
 * GPL-2.0-or-later. Changed: only the drawing and the scale, for the elements and colors of this page.
 */
import { el } from './app.js';

const LIGHT_SCALE = [-30, -4];
export function lightBar([lo, hi]) {
  const [a, b] = LIGHT_SCALE;
  const pct = (v) => ((Math.max(a, Math.min(b, v)) - a) / (b - a)) * 100;
  const edge = (hi - lo) * 0.16;
  const box = el('div', { class: 'nj-light' });
  const track = el('div', { class: 'nj-light-track' });
  [lo, lo + edge, hi - edge, hi].forEach((v, i) => track.style.setProperty('--e' + i, pct(v).toFixed(2) + '%'));
  const needle = el('i', { class: 'nj-light-needle none' });
  needle.hidden = true;
  track.append(needle);
  const marks = el('div', { class: 'nj-light-marks' });
  for (const [v, cls, text] of [[lo, 'bad', String(lo)], [lo + edge, 'warn', ''], [hi - edge, 'warn', ''],
    [hi, 'bad', String(hi) + ' dBm']]) {
    const m = el('span', { class: 'nj-light-mark ' + cls });
    m.style.left = pct(v).toFixed(2) + '%';
    if (text) m.append(el('span', {}, text));
    marks.append(m);
  }
  box.title = `Class B+ Rx range: ${lo} dBm (sensitivity) to ${hi} dBm (overload)`;
  box.append(track, marks);
  return {
    el: box,
    set(v, ver) {
      needle.hidden = v === null || v === undefined;
      if (!needle.hidden) needle.style.left = pct(v).toFixed(2) + '%';
      needle.className = 'nj-light-needle ' + (ver || 'none');
    },
  };
}

const SVG = 'http://www.w3.org/2000/svg';
const svg = (tag, attrs, text) => {
  const n = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attrs || {})) n.setAttribute(k, v);
  if (text !== undefined) n.textContent = text;
  return n;
};

const FY = 64;        /* the fibre's axis */
const N_DS = 6;       /* light particles on the way in */
const N_US = 4;       /* laser pulses on the way out */
const DUR = { ds: 3200, us: 2600 };

/* The way each one travels, as keyframes of a translation: down the fibre
   to the filter, then down into the photodiode; and from the laser out. */
const DS_PATH = [
  { transform: `translate(-4px, ${FY - 2.5}px)`, opacity: 0 },
  { opacity: 1, offset: 0.07 },
  { transform: `translate(108px, ${FY - 2.5}px)`, offset: 0.78 },
  { opacity: 1, offset: 0.9 },
  { transform: `translate(108px, ${FY + 16}px)`, opacity: 0 },
];
const US_PATH = [
  { transform: `translate(162px, ${FY + 2.5}px)`, opacity: 0 },
  { opacity: 1, offset: 0.08 },
  { opacity: 1, offset: 0.88 },
  { transform: `translate(-8px, ${FY + 2.5}px)`, opacity: 0 },
];

/* Where in its run a dot reaches the photodiode, and a dash leaves the laser. */
const DS_ARRIVE = 0.96;
const US_LEAVE = 0.03;

/*
 * A diode as a flash: its body, and a burst on the side the light comes in
 * or goes out by. toward is in degrees, 0 to the left (the laser sends down
 * the fibre), 90 up (the photodiode takes the light from the filter above).
 */
const BURST = [[-58, 5], [-42, 12], [-27, 6.5], [-9, 13.5], [8, 6.5], [26, 12], [44, 6], [58, 4.6]];
function diode(cx, cy, toward, size, cls) {
  const g = svg('g', { class: 'flash ' + cls, transform: `translate(${cx} ${cy}) rotate(${toward})` });
  const pts = BURST.map(([a, r]) => {
    const t = (180 + a) * Math.PI / 180;
    return `${(r * size * Math.cos(t)).toFixed(2)},${(r * size * Math.sin(t)).toFixed(2)}`;
  });
  const burst = svg('polygon', { class: 'burst', points: pts.join(' ') });
  const body = svg('circle', { class: 'body', r: 4.5 });
  g.append(burst, body);
  return { g, burst, body };
}

/* One flash per period, lit at the moment `at` (ms on the particles' clock). */
const BURST_KF = [
  { opacity: 0.16, transform: 'scale(0.8)' },
  { opacity: 1, transform: 'scale(1.12)', offset: 0.08 },
  { opacity: 0.16, transform: 'scale(0.86)', offset: 0.45 },
  { opacity: 0.16, transform: 'scale(0.8)' },
];
const BODY_KF = [{ fillOpacity: 0.15 }, { fillOpacity: 0.95, offset: 0.08 }, { fillOpacity: 0.15, offset: 0.45 }, { fillOpacity: 0.15 }];
function flashes(d, period, at) {
  const x = (((at - 0.08 * period) % period) + period) % period;
  const o = { duration: period, iterations: Infinity, delay: x - period };
  return [d.burst.animate(BURST_KF, o), d.body.animate(BODY_KF, o)];
}

/* A rate as a speed: an idle line still moves, slowly; a gigabit runs. */
const speed = (bps) => (bps === null || bps === undefined ? 0.5
  : Math.max(0.5, Math.min(3.2, 0.5 + Math.log10(1 + bps / 1000) / 2.2)));

export function drawStick(model) {
  const s = svg('svg', { viewBox: '0 0 320 128', class: 'nj-stick', role: 'img' });
  s.append(svg('title', {}, 'Downstream 1490 nm, upstream 1310 nm. '
    + 'Colour and speed are for display only.'));
  s.append(svg('line', { class: 'jacket', x1: -6, y1: FY, x2: 40, y2: FY }));
  s.append(svg('line', { class: 'core', x1: -6, y1: FY, x2: 66, y2: FY }));
  s.append(svg('rect', { class: 'conn', x: 32, y: FY - 14, width: 34, height: 28, rx: 4 }));
  s.append(svg('rect', { class: 'shell', x: 64, y: 22, width: 236, height: 84, rx: 12 }));
  s.append(svg('line', { class: 'shell-hi', x1: 78, y1: 25.5, x2: 286, y2: 25.5 }));
  s.append(svg('rect', { class: 'pcb', x: 72, y: 30, width: 132, height: 68, rx: 7 }));
  s.append(svg('line', { class: 'core', x1: 64, y1: FY, x2: 168, y2: FY }));
  s.append(svg('line', { class: 'filter', x1: 100, y1: FY - 11, x2: 116, y2: FY + 11 }));
  s.append(svg('rect', { class: 'can', x: 168, y: FY - 12, width: 32, height: 24, rx: 5 }));
  const ld = diode(168, FY, 0, 1, 'ld');
  s.append(svg('rect', { class: 'can', x: 96, y: FY + 18, width: 24, height: 15, rx: 4 }));
  const pd = diode(108, FY + 18, 90, 0.7, 'pd');
  s.append(ld.g, pd.g);
  s.append(svg('text', { class: 'lbl ds', x: 124, y: FY + 31 }, '1490 nm \u2193'));
  s.append(svg('text', { class: 'lbl us', x: 200, y: FY - 17, 'text-anchor': 'end' }, '1310 nm \u2191'));
  const cut = model.lastIndexOf('-');
  s.append(svg('text', { class: 'eng', x: 252, y: FY - 3, 'text-anchor': 'middle' }, cut > 0 ? model.slice(0, cut) : 'GPON SFP'));
  s.append(svg('text', { class: 'eng', x: 252, y: FY + 10, 'text-anchor': 'middle' }, cut > 0 ? model.slice(cut + 1) : model));
  for (let i = 0; i < 4; i++) s.append(svg('rect', { class: 'gold', x: 300, y: 40 + i * 13, width: 16, height: 8, rx: 1.5 }));
  s.append(svg('path', { class: 'arrow ds', d: `M6 ${FY - 15}h16m-4 -4l4 4l-4 4` }));
  s.append(svg('path', { class: 'arrow us', d: `M22 ${FY + 15}h-16m4 -4l-4 4l4 4` }));

  const ds = svg('g', { class: 'p-ds' });
  const us = svg('g', { class: 'p-us' });
  for (let i = 0; i < N_DS; i++) ds.append(svg('circle', { r: 2.8 }));
  for (let i = 0; i < N_US; i++) us.append(svg('ellipse', { rx: 4.5, ry: 1.9 }));
  s.append(ds, us);

  /* The motion, with the Web Animations API: a rate change sets each
     animation's playback rate, which keeps every particle where it is. */
  const still = typeof matchMedia === 'function' && matchMedia('(prefers-reduced-motion: reduce)').matches;
  const anims = { ds: [], us: [] };
  if (!still && typeof Element.prototype.animate === 'function') {
    [...ds.children].forEach((c, k) => anims.ds.push(c.animate(DS_PATH,
      { duration: DUR.ds, iterations: Infinity, delay: -k * DUR.ds / N_DS })));
    [...us.children].forEach((c, k) => anims.us.push(c.animate(US_PATH,
      { duration: DUR.us, iterations: Infinity, delay: -k * DUR.us / N_US })));
    /* The flashes: the photodiode as each dot comes down into it, the laser
       as each dash leaves it. They share the clock and the rate changes of
       the particles, so they stay in step at any speed. */
    anims.ds.push(...flashes(pd, DUR.ds / N_DS, DS_ARRIVE * DUR.ds));
    anims.us.push(...flashes(ld, DUR.us / N_US, US_LEAVE * DUR.us));
  } else {
    ds.style.display = 'none';
    us.style.display = 'none';
  }
  const all = () => [...anims.ds, ...anims.us];
  const rate = (list, r) => { for (const a of list) if (a.playbackRate !== r) a.updatePlaybackRate(r); };
  const onVis = () => { for (const a of all()) { if (document.hidden) a.pause(); else a.play(); } };
  document.addEventListener('visibilitychange', onVis);

  return {
    s,
    /* light: dBm or null; los; laser on; rates in bit/s. */
    set({ rx, los, laser, down, up }) {
      const nolight = los || rx === null;
      s.setAttribute('class', 'nj-stick' + (nolight ? ' nolight' : '') + (los ? ' los' : '') + (laser ? '' : ' laseroff'));
      /* Brighter light, brighter particles: -28 to -8 dBm. */
      if (rx !== null) ds.style.opacity = String(Math.max(0.35, Math.min(1, 0.35 + (rx + 28) / 20 * 0.65)));
      rate(anims.ds, speed(down));
      rate(anims.us, speed(up));
    },
    stop() {
      document.removeEventListener('visibilitychange', onVis);
      for (const a of all()) a.cancel();
    },
  };
}

