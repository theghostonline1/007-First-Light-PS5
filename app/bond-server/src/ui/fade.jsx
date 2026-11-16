// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// A smooth colour change for small pieces. The engine animates opacity and movement, not colour, so
// the new colours are drawn as a layer over the old ones and fade in; the old layer goes once the new
// one is fully there. Keep it to small boxes: a fading layer repaints its box every frame.
import {useEffect, useRef, useState} from 'react';
import {View, motion} from '@ps5-react/core';

const FADE = {type: 'tween', duration: 0.7, ease: 'easeInOut'};

/** Renders render(value) for the current value, cross-fading from the last one when it changes. */
export const FILL = {position: 'absolute', left: 0, top: 0, right: 0, bottom: 0};

export function ColorFade({value, render, style = FILL}) {
  const id = useRef(0);
  const [layers, setLayers] = useState(() => [{id: 0, value}]);
  const key = JSON.stringify(value);
  useEffect(() => {
    setLayers(current => (JSON.stringify(current[current.length - 1].value) === key ? current
      : [...current.slice(-1), {id: ++id.current, value}]));
  }, [key]); // eslint-disable-line react-hooks/exhaustive-deps
  const settle = done => setLayers(current => (current.length > 1 && current[current.length - 1].id === done ? current.slice(-1) : current));
  return (
    <View style={style}>
      {layers.map((layer, index) => (index === 0 && layers.length === 1) || index < layers.length - 1 ? (
        <View key={layer.id} className="absolute inset-0">{render(layer.value)}</View>
      ) : (
        <motion.View key={layer.id} className="absolute inset-0" initial={{opacity: 0}} animate={{opacity: 1}}
          transition={FADE} onAnimationComplete={() => settle(layer.id)}>
          {render(layer.value)}
        </motion.View>
      ))}
    </View>
  );
}
