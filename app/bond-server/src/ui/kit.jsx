// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The building blocks, from Ghost Stream's kit (Ghost Store's, Ghost VR's, Ghost Play's): glass panels
// with hairline edges, a ring and a light on whatever has focus, gliding pills for choices. The main
// action and the chosen pill take the game's colours.
import {memo, useEffect, useRef, useState} from 'react';
import {View, Text, Image, Svg, Path, Circle, FocusScope, motion, AnimatePresence, transitions,
  useIsFocused} from '@ps5-react/core';
import {ICONS} from '../../icons.js';
import {FocusLight} from '../../ui.jsx';
import {ACCENT, BAD, COLOR, ON_ACCENT, TINT, px, washGradient} from '../theme.js';

const ALIAS = {chevronRight: 'chevron', link: 'globe'};

/** A baked icon mask in any colour; size in logical px. */
export const Icon = memo(function Icon({name, size = 24, color = COLOR.snow}) {
  const icon = ICONS[ALIAS[name] || name] || ICONS.info;
  return <Image source={icon[size > 26 ? 1 : 0]} style={{width: px(size), height: px(size), tintColor: color}} />;
});

const WASH_GRADIENT = (angle = 120) => washGradient(angle);
const WASH_GRADIENT_LIT = washGradient(120, true);

/**
 * The main action in the game's wash with the running light when focused (`tone="stop"`: a dark glass
 * button with a red stop mark); the others are quiet glass buttons that take a light ring.
 */
export function Button({icon, label, onPress, primary, tone, big, autoFocus, focusKey, onFocus, onBlur, disabled}) {
  const [focused, setFocused] = useState(false);
  const height = big ? 'h-[64px]' : 'h-[54px]';
  const focus = () => { setFocused(true); onFocus?.(); };
  const blur = () => { setFocused(false); onBlur?.(); };
  if (primary || tone === 'stop') {
    const stop = tone === 'stop';
    const look = stop
      ? {backgroundColor: focused ? COLOR.lifted : COLOR.raised, borderWidth: px(2), borderColor: focused ? BAD : '#5a2a30'}
      : disabled ? {backgroundColor: COLOR.line} : {backgroundGradient: focused ? WASH_GRADIENT_LIT : WASH_GRADIENT()};
    return (
      <View onPress={disabled ? undefined : onPress} autoFocus={autoFocus} focusKey={focusKey} onFocus={focus} onBlur={blur}
        className={`flex-row items-center ${height} pl-[20px] pr-[28px] gap-[14px] rounded-2xl`}
        style={look}>
        {stop
          ? <View className="w-[30px] h-[30px] rounded-full items-center justify-center" style={{backgroundColor: `${BAD}33`}}>
              <View className="w-[12px] h-[12px] rounded-[3px]" style={{backgroundColor: BAD}} />
            </View>
          : icon ? <Icon name={icon} size={big ? 26 : 22} color={stop ? COLOR.white : ON_ACCENT} /> : null}
        <Text className={big ? 'font-heavy text-[21px]' : 'font-heavy text-[17px]'} style={{color: stop || disabled ? COLOR.white : ON_ACCENT}}>{label}</Text>
        {focused && !disabled ? <FocusLight color="#ffffff" radius={px(16)} /> : null}
      </View>
    );
  }
  return (
    <View onPress={disabled ? undefined : onPress} autoFocus={autoFocus} focusKey={focusKey} onFocus={focus} onBlur={blur}
      className={`flex-row items-center ${height} px-[22px] gap-[10px] rounded-2xl bg-raised/80 border-2 border-white/10 focused:border-snow focused:bg-lifted`}>
      {icon ? <Icon name={icon} size={20} color={focused ? COLOR.snow : COLOR.soft} /> : null}
      <Text className={focused ? 'font-semi text-[16px] text-snow' : 'font-semi text-[16px] text-soft'}>{label}</Text>
    </View>
  );
}

// The segmented control: every choice in view, a rose to violet pill glides to the chosen one.
function SegmentLabel({text, selected}) {
  const focused = useIsFocused();
  return (
    <Text focused={focused} className={selected ? 'font-semi text-[15px]' : 'font-semi text-[15px] text-muted focused:text-snow'}
      style={selected ? {color: ON_ACCENT} : undefined}>{text}</Text>
  );
}

export function Segmented({options, value, onPick, width = 104, keyPrefix = 'seg', onFocusAny, dim}) {
  const index = Math.max(0, options.findIndex(option => option.value === value));
  return (
    <FocusScope wrap restoreFocus={false}>
      <View className={dim ? 'self-start relative flex-row gap-1 p-1 rounded-full bg-ink/70 border border-white/10 opacity-60'
        : 'self-start relative flex-row gap-1 p-1 rounded-full bg-ink/70 border border-white/10'}>
        <motion.View className="absolute top-1 left-1 h-9 rounded-full"
          style={{width: px(width), backgroundGradient: WASH_GRADIENT(90)}}
          initial={false} animate={{x: index * (width + 4)}} transition={transitions.focus} />
        {options.map(option => (
          <View key={String(option.value)} focusKey={`${keyPrefix}:${option.value}`}
            onPress={() => onPick(option.value)} onFocus={onFocusAny} style={{width: px(width)}}
            className="h-9 items-center justify-center rounded-full border-2 border-transparent focused:border-snow">
            <SegmentLabel text={option.seg || option.label} selected={option.value === value} />
          </View>
        ))}
      </View>
    </FocusScope>
  );
}

/** A plain fact chip with an icon. */
export function Chip({icon, children, tone}) {
  const color = tone === 'good' ? COLOR.good : tone === 'bad' ? BAD : tone === 'warn' ? COLOR.warn : tone === 'accent' ? TINT : COLOR.soft;
  return (
    <View className="flex-row items-center h-[32px] pl-[10px] pr-[12px] gap-[7px] rounded-full bg-ink/55 border border-white/10">
      {icon ? <Icon name={icon} size={16} color={color} /> : null}
      <Text className="font-semi text-[13px]" style={{color}}>{children}</Text>
    </View>
  );
}

// The screens' glass cards are Views with 'rounded-3xl bg-panel/75 border border-white/10 overflow-hidden'
// (class names must be known at build time, so each card spells them out).

/** The dot that breathes while the game is online. */
export function LiveDot({size = 10, color = ACCENT}) {
  return (
    <motion.View className="rounded-full" style={{width: px(size), height: px(size), backgroundColor: color}}
      initial={{opacity: 0.35}} animate={{opacity: 1}}
      transition={{duration: 0.9, ease: 'easeInOut', repeat: Infinity, repeatType: 'reverse'}} />
  );
}

export function Spinner({size = 28, color = TINT}) {
  return (
    <View className="animate-spin">
      <Svg width={px(size)} height={px(size)} viewBox="0 0 24 24">
        <Circle cx={12} cy={12} r={10} stroke={`${color}33`} strokeWidth={2.5} fill="none" />
        <Path d="M12 2a10 10 0 0 1 10 10" stroke={color} strokeWidth={2.5} fill="none" strokeLinecap="round" />
      </Svg>
    </View>
  );
}

/**
 * The last values as thin bars, newest on the right; `max` scales them (default: the largest seen).
 * Width and height in logical px.
 */
export const Spark = memo(function Spark({values, width = 220, height = 44, color = ACCENT, max, count = 40}) {
  const shown = values.slice(-count);
  const top = max || Math.max(1, ...shown);
  const gap = 2;
  const bar = Math.max(1, (width - gap * (count - 1)) / count);
  return (
    <View className="flex-row items-end" style={{width: px(width), height: px(height), gap: px(gap)}}>
      {Array.from({length: count - shown.length}, (_, i) => (
        <View key={`e${i}`} className="rounded-full bg-white/10" style={{width: px(bar), height: px(2)}} />
      ))}
      {shown.map((v, i) => (
        <View key={i} className="rounded-full" style={{width: px(bar), height: px(Math.max(2, Math.min(1, v / top) * height)),
          backgroundColor: i === shown.length - 1 ? '#ffffff' : color, opacity: 0.35 + 0.65 * ((i + 1) / shown.length)}} />
      ))}
    </View>
  );
});

// The toast: a one-line card that pops in bottom right with the game's colour bar (red for errors).
export function useToast() {
  const [toast, setToast] = useState(null);
  const timer = useRef(null);
  useEffect(() => () => clearTimeout(timer.current), []);
  const show = (message, {error = false, ms = 2800} = {}) => {
    clearTimeout(timer.current);
    setToast({message, error, key: Date.now()});
    timer.current = setTimeout(() => setToast(null), ms);
  };
  return [toast, show];
}

export function Toast({toast}) {
  return (
    <AnimatePresence>
      {toast ? (
        <motion.View key={toast.key} className="absolute bottom-[56px] right-[64px] w-[380px] py-4 pl-6 pr-4 rounded-2xl
          bg-raised border border-white/10 overflow-hidden"
          initial={{opacity: 0, y: 24}} animate={{opacity: 1, y: 0}}
          exit={{opacity: 0, y: 12, transition: transitions.exit}} transition={transitions.pop}>
          <View className="absolute left-0 top-0 bottom-0 w-[4px]" style={{backgroundColor: toast.error ? BAD : ACCENT}} />
          <Text numberOfLines={2} className="font-semi text-[15px] text-snow">{toast.message}</Text>
        </motion.View>
      ) : null}
    </AnimatePresence>
  );
}
