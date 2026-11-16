// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The light behind the app (Ghost Stream's and Ghost Store's GPU stage): the backdrop art drifting
// blurred behind everything, an aurora in the game's colours that brightens while the game is online,
// a halo gliding behind the focused card and a light sweep when focus settles. The controller's light
// bar takes the game's colour. Without the stage, two soft software glows stand in.
import {memo, useEffect, useRef, useSyncExternalStore} from 'react';
import {View, Controller, Stage, focusedRect, motion} from '@ps5-react/core';
import {ACCENT, ACCENT2, DEEP, INK, hexNum, mix, px} from '../theme.js';
import {focusedKey} from './focus.jsx';

const ART = '/app0/data/backdrop.jpg';

function createStore(initial) {
  let value = initial;
  const listeners = new Set();
  return {
    get: () => value,
    set(next) { value = next; for (const listener of listeners) listener(); },
    subscribe(listener) { listeners.add(listener); return () => listeners.delete(listener); },
  };
}

/** {mood, live}: how the backdrop is lit. */
export const ambient = createStore({mood: 'main', live: false});

const MOODS = {
  main: {blur: 0.35, dim: 0.42, aurora: 0.5},   // the Server page: the art reads as art
  calm: {blur: 0.9, dim: 0.6, aurora: 0.4},     // activity, report, settings: a colour field
};

let stageOn = null;
export const hasStage = () => {
  if (stageOn === null) { try { stageOn = Stage.available(); } catch { stageOn = false; } }
  return stageOn;
};

export function light(mood, live) {
  const current = ambient.get();
  if (current.mood === mood && current.live === live && current.set) return;
  ambient.set({mood, live, set: true});
  const look = MOODS[mood] || MOODS.calm;
  if (hasStage()) {
    Stage.setTint(ACCENT, ACCENT2, {aurora: live ? Math.min(0.85, look.aurora + 0.25) : look.aurora});
    Stage.setBase(INK, mix(DEEP, INK, 0.8));
    Stage.setArt(ART, {fadeMs: 650, blur: look.blur, dim: live ? look.dim - 0.06 : look.dim});
  }
  try { Controller.setLightBar(live ? ACCENT : mix(ACCENT, '#000000', 0.45)); } catch { /* a nicety */ }
}

// --- the halo follows the focused element -------------------------------------------------------

const halos = new Map();
/** focusKey -> {color, radius}: elements say what their halo looks like. */
export function registerHalo(key, color = ACCENT, radius = 18) {
  halos.set(key, {color, radius});
  return () => { if (halos.get(key)?.color === color) halos.delete(key); };
}

export function useHalo(key, color = ACCENT, radius = 18) {
  useEffect(() => registerHalo(key, color, radius), [key, color, radius]);
}

/** One loop in the shell: the halo glides to the focused element, a light sweeps it when focus settles. */
export function HaloFollower() {
  const last = useRef({key: null, rect: '', since: 0, swept: false});
  useEffect(() => {
    if (!hasStage()) return undefined;
    Stage.setMotion(true);
    const id = setInterval(() => {
      const key = focusedKey();
      const look = key ? halos.get(key) : null;
      const state = last.current;
      if (!look) {
        if (state.key) { Stage.halo(); state.key = null; state.rect = ''; }
        return;
      }
      const r = focusedRect();
      if (!r) return;
      const rect = `${Math.round(r.x)},${Math.round(r.y)},${Math.round(r.width)},${Math.round(r.height)}`;
      const now = Date.now();
      if (key !== state.key || rect !== state.rect) {
        Stage.halo({x: r.x, y: r.y, w: r.width, h: r.height}, {radius: px(look.radius), color: hexNum(look.color), strength: 0.6, spread: 30});
        if (key !== state.key) { state.since = now; state.swept = false; }
        state.key = key;
        state.rect = rect;
      } else if (!state.swept && now - state.since > 420) {
        state.swept = true;
        Stage.sweep({x: r.x, y: r.y, w: r.width, h: r.height}, {radius: px(look.radius), ms: 760});
      }
    }, 33);
    return () => clearInterval(id);
  }, []);
  return null;
}

/** Sparks from the focused element: the game going online. */
export function burstHere(color = ACCENT) {
  if (!hasStage()) return;
  const r = focusedRect();
  if (r) Stage.burst(r.x + r.width / 2, r.y + r.height / 2, hexNum(color));
}

// --- without the stage -------------------------------------------------------------------------------

const glow = (hex, strength) => ({type: 'radial', stops: [
  {color: `${hex}${Math.round(strength * 255).toString(16).padStart(2, '0')}`, offset: 0},
  {color: `${hex}${Math.round(strength * 0.45 * 255).toString(16).padStart(2, '0')}`, offset: 0.33},
  {color: `${hex}00`, offset: 0.7},
]});
const box = (left, top, size) => ({position: 'absolute', left: px(left), top: px(top), width: px(size), height: px(size)});

/** Always under the screens: on the stage a soft shade for the text; without it, the glows. */
export const Backdrop = memo(function Backdrop() {
  const {live} = useSyncExternalStore(ambient.subscribe, ambient.get);
  if (hasStage()) {
    return (
      <View className="absolute inset-0" pointerEvents="none">
        <View className="absolute left-0 top-0 bottom-0 w-[760px] bg-gradient-to-r from-ink/60 to-transparent" />
        <View className="absolute left-0 right-0 bottom-0 h-[140px] bg-gradient-to-t from-ink/85 to-transparent" />
      </View>
    );
  }
  return (
    <View className="absolute inset-0 bg-ink overflow-hidden" pointerEvents="none">
      <motion.View style={{...box(560, -560, 1200), backgroundGradient: glow(ACCENT, live ? 0.5 : 0.36)}}
        initial={false} animate={{x: live ? -20 : 0}} transition={{type: 'spring', stiffness: 40, damping: 18}} />
      <View style={{...box(-460, 260, 1100), backgroundGradient: glow(ACCENT2, ACCENT2 === DEEP ? 0.4 : 0.3)}} />
      <View className="absolute left-0 right-0 bottom-0 h-[140px] bg-gradient-to-t from-ink/85 to-transparent" />
    </View>
  );
});
