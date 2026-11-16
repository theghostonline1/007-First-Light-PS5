// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The shared pieces, from Ghost Stream's (Ghost Store's, Ghost VR's, Ghost Play's): the wordmark,
// controller hints, the focus light and the page motion. The screens' other blocks are in src/ui/kit.jsx.
import {useEffect} from 'react';
import {View, Text, Image, Animated, Easing, useAnimatedValue, transitions} from '@ps5-react/core';
import btnCross from './assets/btn-cross.png';
import btnCircle from './assets/btn-circle.png';
import btnTriangle from './assets/btn-triangle.png';
import btnSquare from './assets/btn-square.png';
import {BUTTON} from './art.js';
import {GAME} from './game.js';
import {ACCENT2, ACCENT_HI, DEEP, mix} from './src/theme.js';

export const rise = {
  hidden: {opacity: 0, y: 12},
  shown: {opacity: 1, y: 0, transition: transitions.panel},
  gone: {opacity: 0, transition: transitions.exit},
};

/** The game's word with ONLINE after it, as on its site tile (font sizes are baked from the classes). */
export function Wordmark() {
  return (
    <View className="flex-row items-end">
      <Text className="font-display text-[64px] text-snow tracking-[-0.5px]">{GAME.word}</Text>
      <Text className="font-display text-[26px] tracking-[3px] ml-[14px] mb-[11px]" style={{color: ACCENT2 === DEEP ? ACCENT_HI : mix(ACCENT2, '#ffffff', 0.15)}}>ONLINE</Text>
    </View>
  );
}

const key = 'h-[22px] px-[6px] rounded-md border-2 border-soft justify-center';
const word = text => <View className={key}><Text className="font-semi text-[11px] text-soft">{text}</Text></View>;
const pair = (a, b) => <View className="flex-row gap-1">{word(a)}{word(b)}</View>;
const GLYPHS = {
  cross: <Image source={btnCross} style={{width: BUTTON, height: BUTTON}} />,
  circle: <Image source={btnCircle} style={{width: BUTTON, height: BUTTON}} />,
  triangle: <Image source={btnTriangle} style={{width: BUTTON, height: BUTTON}} />,
  square: <Image source={btnSquare} style={{width: BUTTON, height: BUTTON}} />,
  shoulders: pair('L1', 'R1'),
  r2: word('R2'),
  options: word('OPTIONS'),
};

/** items: [glyph, label] pairs; glyph is cross, circle, triangle, square, shoulders or options. */
export function Hints({items}) {
  return (
    <View className="flex-row items-center gap-7">
      {items.filter(Boolean).map(([name, label]) => (
        <View key={name} className="flex-row items-center gap-2">
          {GLYPHS[name]}
          <Text className="font-inter text-[14px] text-soft">{label}</Text>
        </View>
      ))}
    </View>
  );
}

// The PS5-style light running around a focused element's border. Mount it only on the focused
// element, so one light runs at a time; radius is in render px.
export function FocusLight({color, radius, width = 4}) {
  const phase = useAnimatedValue(0);
  useEffect(() => {
    const run = Animated.loop(Animated.timing(phase, {toValue: 1, duration: 2400, easing: Easing.linear}));
    run.start();
    return () => run.stop();
  }, []); // eslint-disable-line react-hooks/exhaustive-deps
  return (
    <Animated.View pointerEvents="none" style={{position: 'absolute', left: 0, top: 0, right: 0, bottom: 0,
      borderRadius: radius, borderSweepColor: color, borderSweepWidth: width, borderSweepLength: 0.35,
      borderSweepPhase: phase}} />
  );
}
