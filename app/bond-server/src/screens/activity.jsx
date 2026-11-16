// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// Activity: the patcher's timeline on the left (each step with its time), the game's requests on the
// right with how many came each second, and the log's last lines under them. Cross on the requests
// keeps only the ones that failed; Cross on the log keeps only warnings and errors.
import {useState} from 'react';
import {View, Text, motion} from '@ps5-react/core';
import {Icon, Spark} from '../ui/kit.jsx';
import {useHalo} from '../ui/stage.jsx';
import {rise} from '../../ui.jsx';
import {ACCENT, BAD, COLOR, GOOD, TINT, WARN, px, washGradient} from '../theme.js';

const clock = iso => (iso ? iso.slice(11, 19) : '');
const LEVEL = {ERROR: BAD, WARN: WARN};

// Sizes are styles (render px): Tailwind classes must be literal.
function Card({focusKey, width, height, gap = 12, children, onPress}) {
  useHalo(focusKey, ACCENT, 24);
  return (
    <View focusKey={focusKey} onPress={onPress} className="rounded-3xl bg-panel/75 border-2 border-white/10 focused:border-snow overflow-hidden"
      style={{width: width ? px(width) : undefined, height: px(height), paddingLeft: px(24), paddingRight: px(24), paddingTop: px(20),
        paddingBottom: px(20), gap: px(gap)}}>
      {children}
    </View>
  );
}

function Head({icon, title, right}) {
  return (
    <View className="flex-row items-center gap-[10px] h-[26px]">
      <Icon name={icon} size={20} color={TINT} />
      <Text className="font-heavy text-[17px] text-snow">{title}</Text>
      <View className="flex-1" />
      {right}
    </View>
  );
}

function Timeline({status}) {
  const items = (status?.timeline || []).slice(-10).reverse();
  return (
    <Card focusKey="activity:timeline" width={392} height={530} gap={14}>
      <Head icon="clock" title="Server" />
      {items.length ? items.map((t, i) => (
        <View key={`${t.at}${i}`} className="flex-row gap-[12px]">
          <View className="items-center w-[10px] pt-[6px]">
            <View className="w-[9px] h-[9px] rounded-full" style={i === 0 ? {backgroundGradient: washGradient(135)} : {backgroundColor: COLOR.line}} />
          </View>
          <View className="flex-1">
            <Text className="font-semi text-[12px] text-muted">{clock(t.at)}</Text>
            <Text numberOfLines={2} className={i === 0 ? 'font-semi text-[14px] text-snow leading-[19px]' : 'font-mid text-[14px] text-soft leading-[19px]'}>{t.text}</Text>
          </View>
        </View>
      )) : <Text className="font-mid text-[14px] text-muted">The server isn't answering</Text>}
    </Card>
  );
}

function Requests({status, history, errorsOnly, onToggle}) {
  const all = status?.requests || [];
  const list = (errorsOnly ? all.filter(r => r.status >= 400 || r.status < 200) : all).slice(-7).reverse();
  return (
    <Card focusKey="activity:requests" onPress={onToggle} height={282} gap={10}>
      <Head icon="globe" title={errorsOnly ? 'Failed requests' : 'Requests'}
        right={<Spark values={history} width={200} height={24} count={60} />} />
      {list.length ? list.map((r, i) => (
        <View key={`${r.at}${i}`} className="flex-row items-center gap-[12px] h-[28px]">
          <Text className="font-semi text-[12px] text-muted w-[62px]">{clock(r.at)}</Text>
          <Text className="font-heavy text-[13px] w-[38px]" style={{color: r.status >= 400 || r.status < 200 ? BAD : GOOD}}>{String(r.status)}</Text>
          <Text className="font-semi text-[12px] text-muted w-[44px]">{r.method}</Text>
          <Text numberOfLines={1} className="flex-1 font-mid text-[14px] text-soft">{r.body ? `${r.path.split('?')[0]}  ·  ${r.body}` : r.path.split('?')[0]}</Text>
          <Text className="font-semi text-[12px] text-muted">{`${r.ms} ms`}</Text>
        </View>
      )) : <Text className="font-mid text-[14px] text-muted">{errorsOnly ? 'None failed' : 'None from the game yet'}</Text>}
    </Card>
  );
}

function Log({status, problemsOnly, onToggle}) {
  const all = status?.log || [];
  const lines = (problemsOnly ? all.filter(l => / (WARN|ERROR) /.test(l)) : all).slice(-7);
  return (
    <Card focusKey="activity:log" onPress={onToggle} height={226} gap={8}>
      <Head icon="file" title={problemsOnly ? 'Warnings and errors' : 'Log'} />
      {lines.length ? lines.map((l, i) => {
        const level = / (WARN|ERROR) /.exec(l)?.[1];
        return (
          <Text key={`${i}${l.slice(0, 24)}`} numberOfLines={1} className="font-mid text-[12px] leading-[17px]"
            style={{color: LEVEL[level] || COLOR.soft}}>{`${clock(l.slice(0, 24))}  ${l.slice(31)}`}</Text>
        );
      }) : <Text className="font-mid text-[14px] text-muted">{problemsOnly ? 'No warnings' : 'Nothing yet'}</Text>}
    </Card>
  );
}

export function ActivityScreen({server}) {
  const [errorsOnly, setErrorsOnly] = useState(false);
  const [problemsOnly, setProblemsOnly] = useState(false);
  const status = server.status || server.lastStatus;
  return (
    <View className="absolute inset-0 flex-row gap-[22px]">
      <motion.View variants={rise}>
        <Timeline status={status} />
      </motion.View>
      <motion.View variants={rise} className="flex-1 gap-[22px]">
        <Requests status={status} history={server.history} errorsOnly={errorsOnly} onToggle={() => setErrorsOnly(v => !v)} />
        <Log status={status} problemsOnly={problemsOnly} onToggle={() => setProblemsOnly(v => !v)} />
      </motion.View>
    </View>
  );
}
