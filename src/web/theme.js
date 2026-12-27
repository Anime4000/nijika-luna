// SPDX-License-Identifier: GPL-2.0-only
// Before the first paint, so a dark page does not flash white
try { const t = localStorage.getItem('theme'); if (t) document.documentElement.dataset.theme = t; } catch { /* no storage */ }
