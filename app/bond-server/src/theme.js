// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// Colours and sizes shared by the screens, from the game's colours in game.js. Class sizes are logical
// px (1280 wide); numbers in a style are render px (1920 wide), so they go through px().
import {GAME} from '../game.js';

export const S = 1920 / 1280;
export const px = v => Math.round(v * S);

const C = GAME.colors;
export const ACCENT = C.accent;
export const ACCENT_HI = C.hi;
export const DEEP = C.deep;
// The second highlight colour: highlights run from ACCENT to ACCENT2 (GT7's blue to red); else the deep tone.
export const ACCENT2 = C.accent2 || C.deep;
export const TINT = C.tint;
export const ON_ACCENT = C.onAccent;
export const INK = C.ink;
export const WASH = C.wash;
export const BAD = '#ff5d6c';
export const GOOD = '#4cc38a';
export const WARN = '#f5b82e';

export const COLOR = {ink: INK, snow: C.snow, soft: C.soft, muted: C.muted, line: C.line, panel: C.panel,
  raised: C.raised, lifted: C.lifted, accent: ACCENT, accent2: ACCENT2, hi: ACCENT_HI, deep: DEEP, tint: TINT, white: '#ffffff', good: GOOD,
  warn: WARN, bad: BAD};

export const CONTENT_X = 64;   // the screens' left edge, logical px
export const CONTENT_Y = 112;  // below the top bar

/** '#rrggbb' + alpha 0..1 as '#rrggbbaa'. */
export function alpha(hex, a) {
  return String(hex).slice(0, 7) + Math.round(Math.max(0, Math.min(1, a)) * 255).toString(16).padStart(2, '0');
}

/** Mixes '#rrggbb' toward another colour by k (0..1). */
export function mix(hex, target, k) {
  const rgb = h => [16, 8, 0].map(shift => (parseInt(String(h).slice(1, 7), 16) >> shift) & 255);
  const a = rgb(hex), b = rgb(target);
  return `#${a.map((v, i) => Math.round(v + (b[i] - v) * k).toString(16).padStart(2, '0')).join('')}`;
}

export const hexNum = hex => parseInt(String(hex).slice(1, 7), 16);

/** The game's wash as a gradient, for the main action and the chosen pill. */
export const washGradient = (angle = 120, lit = false) => ({type: 'linear', angle, stops: [
  {color: lit ? mix(WASH[0], '#ffffff', 0.18) : WASH[0], offset: 0},
  {color: lit ? mix(WASH[1], '#ffffff', 0.12) : WASH[1], offset: 1}]});
