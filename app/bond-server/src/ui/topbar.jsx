// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The top of every screen (Ghost Stream's): the game's mark and name, the tabs with their icons in a
// glass bar, the open tab ringed by a slowly turning band in the game's colours, then the server's
// state and the clock. Focusing a tab opens it, Cross or Down enters it; L1/R1 switch tabs from anywhere.
import {memo, useEffect, useState} from 'react';
import {View, Text, Image, FocusScope, Animated, Easing, useAnimatedValue, motion, transitions} from '@ps5-react/core';
import {SMALL_MARK} from '../../art.js';
import markSmall from '../../assets/mark-small.png';
import {GAME} from '../../game.js';
import {Icon, LiveDot} from './kit.jsx';
import {ACCENT, ACCENT2, ACCENT_HI, BAD, COLOR, DEEP, INK, TINT, mix, px} from '../theme.js';

export const TABS = [
  {key: 'server', label: 'Server', icon: 'server'},
  {key: 'activity', label: 'Activity', icon: 'stats'},
  {key: 'report', label: 'Report', icon: 'warning'},
  {key: 'settings', label: 'Settings', icon: 'sliders'},
];
const TAB_W = 118, GAP = 4;
const STEP = TAB_W + GAP;
const RING = [ACCENT_HI, ACCENT, mix(ACCENT, ACCENT2, 0.5), ACCENT2, mix(ACCENT2, '#ffffff', 0.35), ACCENT_HI];
const ring = {type: 'conic', width: 3, stops: RING.map((color, i) => ({color, offset: i / (RING.length - 1)}))};

function Brand() {
  return (
    <View className="flex-row items-center gap-[12px]">
      <Image source={markSmall} style={{width: SMALL_MARK, height: SMALL_MARK}} />
      <View className="flex-row items-end gap-[8px]">
        <Text className="font-display text-[24px] text-snow">{GAME.word}</Text>
        <Text className="font-display text-[13px] tracking-[2px] mb-[4px]" style={{color: ACCENT2 === DEEP ? ACCENT_HI : mix(ACCENT2, '#ffffff', 0.15)}}>ONLINE</Text>
      </View>
    </View>
  );
}

function clockText() {
  const now = new Date();
  return `${String(now.getHours()).padStart(2, '0')}:${String(now.getMinutes()).padStart(2, '0')}`;
}

function Clock() {
  const [now, setNow] = useState(clockText);
  useEffect(() => {
    const id = setInterval(() => setNow(clockText()), 15000);
    return () => clearInterval(id);
  }, []);
  return <Text className="font-semi text-[18px] text-snow">{now}</Text>;
}

export const PHASE = {
  stopped: {label: 'STOPPED', dot: COLOR.muted},
  starting: {label: 'STARTING', dot: COLOR.warn},
  waiting: {label: 'READY', dot: COLOR.good},
  patching: {label: 'CONNECTING', dot: COLOR.warn},
  online: {label: 'ONLINE', dot: ACCENT},
  unsupported: {label: 'NOT SUPPORTED', dot: BAD},
  failed: {label: 'NOT PATCHED', dot: BAD},
};

/** The server's state: ONLINE with the breathing dot while the game is on it, else a quiet pill. */
const StatusPill = memo(function StatusPill({phase}) {
  const look = PHASE[phase] || PHASE.stopped;
  if (phase === 'online') {
    return (
      <View className="flex-row items-center gap-[9px] h-[40px] pl-[14px] pr-[16px] rounded-full border-2"
        style={{backgroundColor: `${ACCENT}26`, borderColor: `${ACCENT}aa`}}>
        <LiveDot size={10} />
        <Text className="font-heavy text-[14px] tracking-[2px]" style={{color: TINT}}>{look.label}</Text>
      </View>
    );
  }
  return (
    <View className="flex-row items-center gap-[9px] h-[40px] px-[16px] rounded-full bg-ink/60 border border-white/10">
      <View className="w-[9px] h-[9px] rounded-full" style={{backgroundColor: look.dot}} />
      <Text className="font-heavy text-[13px] text-soft tracking-[2px]">{look.label}</Text>
    </View>
  );
});

function Pill({focused}) {
  const angle = useAnimatedValue(0);
  useEffect(() => {
    const run = Animated.loop(Animated.timing(angle, {toValue: 360, duration: 9000, easing: Easing.linear}));
    run.start();
    return () => run.stop();
  }, []); // eslint-disable-line react-hooks/exhaustive-deps
  return (
    <View className="absolute inset-0">
      <View className="absolute inset-0" style={{borderRadius: px(21), backgroundColor: focused ? mix(DEEP, INK, 0.35) : mix(DEEP, INK, 0.6)}} />
      <Animated.View pointerEvents="none" style={{position: 'absolute', left: 0, top: 0, right: 0, bottom: 0,
        borderRadius: px(21), borderGradient: ring, borderGradientAngle: angle}} />
    </View>
  );
}

const Tab = memo(function Tab({tab, open, onFocus, onBlur, onEnter}) {
  // The first tab takes focus when the app opens, so L1/R1 and Down work from the first press.
  return (
    <View focusKey={`tab:${tab.key}`} autoFocus={tab.key === TABS[0].key} onFocus={() => onFocus(tab.key)} onBlur={() => onBlur(tab.key)}
      onPress={onEnter} className="h-[42px] flex-row items-center justify-center gap-[8px]" style={{width: px(TAB_W)}}>
      <Icon name={tab.icon} size={18} color={open ? COLOR.white : COLOR.muted} />
      <Text className={open ? 'font-semi text-[15px] text-white' : 'font-semi text-[15px] text-muted'}>{tab.label}</Text>
    </View>
  );
});

export const TopBar = memo(function TopBar({tab, inTabs, onSelect, onEnter, phase}) {
  const [focused, setFocused] = useState(null);
  const enter = key => { setFocused(key); onSelect(key); };
  const leave = key => setTimeout(() => setFocused(current => (current === key ? null : current)), 0);
  const index = Math.max(0, TABS.findIndex(t => t.key === tab));
  return (
    <>
      <View className="absolute left-0 right-0 top-0 h-[120px] bg-gradient-to-b from-ink/80 via-ink/35 to-transparent" pointerEvents="none" />
      <View className="absolute left-[64px] right-[64px] top-[24px] h-[54px] flex-row items-center gap-[12px]">
        <Brand />
        <View className="w-[26px]" />
        <FocusScope focusKey="tabs" wrap>
          <View className="relative flex-row p-[5px] rounded-full bg-ink/55 border border-white/10" style={{gap: px(GAP)}}>
            <motion.View className="absolute top-[5px] left-[5px] h-[42px]" style={{width: px(TAB_W)}}
              initial={false} animate={{x: index * STEP}} transition={transitions.focus}>
              <Pill focused={Boolean(focused) && inTabs} />
            </motion.View>
            {TABS.map(t => (
              <Tab key={t.key} tab={t} open={t.key === tab} onFocus={enter} onBlur={leave} onEnter={onEnter} />
            ))}
          </View>
        </FocusScope>
        <View className="flex-1" />
        <StatusPill phase={phase} />
        <View className="w-[6px]" />
        <Clock />
      </View>
    </>
  );
});
