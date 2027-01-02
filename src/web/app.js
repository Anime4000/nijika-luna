// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Sign-in, menu, the pages by their name behind #, and the one save bar. docs/api.md
 * Text of the unit, the OLT or a server goes into the page as text only, never as HTML.
 */
import * as status from './status.js';
import * as service from './service.js';
import * as config from './config.js';
import * as flash from './flash.js';
import * as ponlog from './logger.js';
import * as halfbridge from './halfbridge.js';
import * as about from './about.js';
import * as download from './download.js';
import * as developer from './developer.js';

export const $ = id => document.getElementById(id);

export function el(tag, attrs, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs || {})) {
    if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
    else if (k === 'style') e.style.cssText = v;	// the policy of the page refuses the attribute
    else if (v === true) e.setAttribute(k, '');
    else if (v !== false && v != null) e.setAttribute(k, v);
  }
  e.append(...kids.flat(Infinity).filter(k => k != null && k !== false));
  return e;
}

export const card = (title, ...kids) => el('section', { class: 'card' }, title && el('h2', {}, title), kids);
export const rows = list => el('dl', {}, list.filter(Boolean).map(([k, v, c]) => [el('dt', {}, k), el('dd', { class: c }, v ?? '-')]));
/* One part of a page at a time: [[name, node], ...]. The chosen one stays while the page is open */
export function tabs(list) {
  const bar = el('div', { class: 'tabs', role: 'tablist' }), box = el('div');
  const show = at => {
    [...bar.children].forEach((b, i) => { b.setAttribute('aria-selected', String(i === at)); b.setAttribute('aria-pressed', String(i === at)); });
    list.forEach(([, node], i) => { node.hidden = i !== at; });
  };
  bar.append(...list.map(([name], i) => el('button', { type: 'button', role: 'tab', onclick: () => show(i) }, name)));
  box.append(...list.map(([, node]) => node));
  show(0);
  return [bar, box];
}
export const head = (title, text) => [el('h1', {}, title), el('p', {}, text)];

export class Refused extends Error {}
export async function api(name, form) {
  const r = await fetch('/api/' + name, form ? { method: 'POST', headers: { 'X-Nijika': '1' }, body: new URLSearchParams(form) } : {});
  if (r.status === 401 && name !== 'login') { signIn(); throw new Refused('signed out'); }
  if (name === 'log') return r.text();
  const j = await r.json();
  if (!r.ok) throw new Refused(j.error || 'error ' + r.status);
  return j;
}

const PAGES = {
  Status: { overview: ['Device Status', status.overview], vlan: ['VLAN Status', service.vlans], topology: ['OMCI Topology', service.topology],
    qos: ['QoS Mapper', service.qos], session: ['PPPoE Half-Bridge', halfbridge.status] },
  Network: { host: ['LAN Port', config.host], route: ['Route', config.route], halfbridge: ['PPPoE Half-Bridge', config.halfBridge] },
  GPON: { auth: ['ONT Authentication', config.auth], ont: ['ONT Identity', config.ont], logger: ['PON Logger', ponlog.logger], oltdownload: ['OLT Download', download.page] },
  System: { flash: ['Flash Layout', flash.layout], firmware: ['Firmware Update', flash.firmware], time: ['Time / NTP', config.clock], advanced: ['Advanced', config.advanced], developer: ['Developer Options', developer.page], password: ['Password / Reboot', config.system], log: ['System Log', status.log], about: ['About', about.about], license: ['License / Notice', about.license] },
};

/* Not in the menu: opened from another page */
const INNER = { hood: ['Status', 'Under the Hood', async page => (await import('./hood.js')).show(page)] };

/* ---- notes above the page */
export function note(id, text, kind, ...buttons) {
  $('note-' + id)?.remove();
  if (text) $('notes').append(el('div', { class: 'note ' + (kind || ''), id: 'note-' + id }, el('span', {}, text), buttons));
}

/* ---- changed settings of the page, one bar for all */
let changed = {};
const COST = { none: 'No service impact.', service: 'Service restart.', internet: 'WAN interruption.', reboot: 'Reboot required.' };
export function change(setting, value) {
  if (value === undefined) delete changed[setting.key]; else changed[setting.key] = { value, cost: setting.cost };
  const all = Object.values(changed), order = Object.keys(COST);
  $('savebar').hidden = !all.length;
  $('savetext').textContent = `${all.length} unapplied change${all.length === 1 ? '' : 's'}. ` + (all.length ? COST[order[Math.max(...all.map(c => order.indexOf(c.cost)))]] : '');
}
function forget() { changed = {}; $('savebar').hidden = true; }

let timer;
function trial(seconds) {
  clearInterval(timer);
  note('trial');
  if (!seconds) return;
  const until = Date.now() + seconds * 1000;
  const show = () => {
    const left = Math.round((until - Date.now()) / 1000);
    if (left <= 0) { trial(0); note('saved', 'Confirm timeout. Previous configuration restored.', 'warn'); setTimeout(open, 3000); return; }
    note('trial', `Configuration not confirmed. Automatic rollback in ${left} s.`, 'warn',
      el('button', { class: 'main', onclick: async () => { await api('confirm', {}); trial(0); } }, 'Confirm'),
      el('button', { onclick: async () => { await api('revert', {}); trial(0); note('saved', 'Previous configuration restored.'); setTimeout(open, 3000); } }, 'Rollback'));
  };
  timer = setInterval(show, 1000);
  show();
}

async function save() {
  $('save').disabled = true;
  try {
    const r = await api('settings', Object.fromEntries(Object.entries(changed).map(([k, c]) => [k, c.value])));
    const ip = changed.LAN_IP?.value;
    forget();
    note('saved', 'Configuration applied. ' + COST[r.cost], 'good');
    if (ip) note('address', `Management IP address: ${ip}. Log in to the new address and confirm within ${r.confirm_seconds} s.`, 'warn', el('a', { href: `http://${ip}/` }, 'Open'));
    if (r.confirm_seconds) trial(r.confirm_seconds);
    if (!ip) open();
  } catch (e) { note('saved', 'Apply failed: ' + e.message, 'bad'); }
  $('save').disabled = false;
}

/* ---- the state in the top bar */
export function showState(s) {
  const p = $('pill'), up = s.pon.state === 'O5';
  p.textContent = (s.pon.state || 'PON N/A') + (s.pon.rx_dbm == null ? ' LOS' : ` ${s.pon.rx_dbm.toFixed(1)} dBm`);
  p.className = 'pill ' + (up ? 'good' : s.pon.rx_dbm == null ? 'bad' : 'warn');
}

/* ---- menu and pages */
let stop, shown = 0, oem = false, limited = false, here = [];
/* The image for a release has fewer pages without the Developer Options */
const hides = name => name === 'developer' ? !oem : limited && (name === 'ont' || name === 'flash');
function mark() {
  document.querySelectorAll('nav > div').forEach(d => d.classList.toggle('here', d.dataset.group === here[0]));
  document.querySelectorAll('nav a').forEach(a => a.getAttribute('href') === '#' + here[1] ? a.setAttribute('aria-current', 'page') : a.removeAttribute('aria-current'));
}
function see(s) { oem = s.oem; limited = s.oem && !s.developer; menu(); mark(); }
export const limits = async () => see(await api('session'));
function find(name) {
  for (const [group, pages] of Object.entries(PAGES)) if (Object.hasOwn(pages, name) && !hides(name)) return [group, ...pages[name]];
  return Object.hasOwn(INNER, name) ? INNER[name] : ['Status', ...PAGES.Status.overview];
}

function closeMenus() { document.querySelectorAll('nav > div.open').forEach(d => { d.classList.remove('open'); d.firstChild.setAttribute('aria-expanded', 'false'); }); }

function menu() {
  $('menu').replaceChildren(...Object.entries(PAGES).map(([group, pages]) => {
    const d = el('div', {}, el('button', { 'aria-expanded': 'false', onclick: ev => {
      const was = d.classList.contains('open');
      closeMenus();
      if (!was) { d.classList.add('open'); ev.currentTarget.setAttribute('aria-expanded', 'true'); }
    } }, group + ' \u25be'), el('div', { class: 'drop' }, Object.entries(pages).filter(([name]) => !hides(name)).map(([name, [title]]) => el('a', { href: '#' + name }, title))));
    d.dataset.group = group;
    return d;
  }));
}

export async function open() {
  const name = location.hash.slice(1) || 'overview', [group, title, make] = find(name), me = ++shown;
  stop?.();
  stop = null;
  forget();
  closeMenus();
  document.querySelectorAll('dialog').forEach(d => d.close());
  $('menu').classList.remove('open');
  $('burger').setAttribute('aria-expanded', 'false');
  here = [group, name];
  mark();
  document.title = title + ' - Nijika Luna';
  const page = el('div');
  try {
    const end = await make(page);
    if (me !== shown) { end?.(); return; }
    stop = end;
  } catch (e) {
    if (me !== shown || e.message === 'signed out') return;
    page.append(card('Error', el('p', {}, 'Request failed: ' + e.message), el('button', { onclick: open }, 'Refresh')));
  }
  $('page').replaceChildren(page);
}

/* Reads again each some seconds while the page is open and in front */
export function every(seconds, work) {
  const t = setInterval(() => { if (!document.hidden) work().catch(() => {}); }, seconds * 1000);
  return () => clearInterval(t);
}

/* The bar and the footer of the pages, or the credits below the sign-in */
function frame(signedIn) {
  $('top').hidden = $('foot').hidden = !signedIn;
  $('credits').hidden = signedIn;
}

function signIn(text) {
  shown++;
  stop?.();
  stop = null;
  $('savebar').hidden = true;
  $('notes').replaceChildren();
  frame(false);
  const user = el('input', { id: 'user', type: 'text', value: 'root', autocapitalize: 'none', spellcheck: 'false', autocomplete: 'username' });
  const input = el('input', { id: 'pass', type: 'password', autocomplete: 'current-password' });
  const error = el('p', { class: 'bad', role: 'alert' }, text || '');
  $('page').replaceChildren(el('form', { class: 'login', onsubmit: async ev => {
    ev.preventDefault();
    try { await api('login', { username: user.value.trim(), password: input.value }); start(); } catch (e) { error.textContent = e.message; input.select(); }
  } }, el('h1', {}, 'Nijika Luna'), el('label', { for: 'user' }, 'Username'), user, el('label', { for: 'pass' }, 'Password'), input, error, el('button', { class: 'main' }, 'Log in')));
  input.focus();
}

async function start() {
  const s = await api('session');
  $('host').textContent = s.hostname || 'Nijika Luna';
  document.querySelector('#foot .version').textContent = (s.version || '').replace(/^nijika-/, '');
  document.querySelector('#credits .version').textContent = s.version ? ' \u00b7 ' + s.version : '';
  if (!s.signed_in) { signIn(); return; }
  frame(true);
  see(s);
  note('password', s.no_password ? 'Root password is not set.' : s.default_password && 'Default password in use.', 'warn', el('a', { href: '#password' }, 'Set password'));
  if (s.confirm_seconds) trial(s.confirm_seconds);
  api('status').then(showState).catch(() => {});
  open();
}

menu();
addEventListener('hashchange', open);
document.addEventListener('click', ev => { if (!ev.target.closest('nav')) closeMenus(); });
document.addEventListener('keydown', ev => { if (ev.key === 'Escape') closeMenus(); });
$('burger').onclick = () => $('burger').setAttribute('aria-expanded', $('menu').classList.toggle('open'));
$('logout').onclick = async () => { await api('logout', {}).catch(() => {}); signIn(); };
$('save').onclick = save;
$('discard').onclick = open;
$('theme').onclick = () => {
  const r = document.documentElement, dark = r.dataset.theme ? r.dataset.theme === 'dark' : matchMedia('(prefers-color-scheme: dark)').matches;
  r.dataset.theme = dark ? 'light' : 'dark';
  try { localStorage.setItem('theme', r.dataset.theme); } catch { /* only for this visit */ }
};
start().catch(e => signIn('Device not reachable: ' + e.message));
