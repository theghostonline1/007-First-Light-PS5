// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// Server: the state across the top (the ring, what the server is doing, the game it found with its
// version against the supported builds), and three tiles under it: start or stop the server, start the
// game once the server is waiting for it (so the patcher never attaches late, H8), and what needs a look.
import {memo, useState} from 'react';
import {View, Text, Svg, Circle, Path, FileSystem, motion} from '@ps5-react/core';
import {Icon, Spinner} from '../ui/kit.jsx';
import {useHalo} from '../ui/stage.jsx';
import {FocusLight, rise} from '../../ui.jsx';
import {GAME} from '../../game.js';
import {ebootCheck, versionCheck} from '../data/server.js';
import {ACCENT, ACCENT2, ACCENT_HI, BAD, COLOR, GOOD, ON_ACCENT, TINT, WARN, px, washGradient} from '../theme.js';

const TITLE = {
  stopped: 'Server stopped',
  starting: 'Starting the server',
  waiting: 'Ready for the game',
  patching: 'Connecting the game',
  online: 'Online',
  unsupported: 'Version not supported',
  crashed: 'The game crashed',
  failed: 'The game wasn\'t patched',
};
const RING = {stopped: COLOR.muted, starting: WARN, waiting: GOOD, patching: WARN, online: ACCENT, unsupported: BAD, failed: BAD, crashed: BAD};
const ICON = {stopped: 'power', waiting: 'check', online: 'signal', unsupported: 'warning', failed: 'warning', crashed: 'warning'};

/** Waiting right after the game crashed says so: the ring and the headline name it for 15 minutes. */
function shownPhase(server) {
  const g = server.status?.game;
  if (server.phase === 'waiting' && g && !g.running && g.crashed && g.goneAt && Date.now() - Date.parse(g.goneAt) < 15 * 60000) return 'crashed';
  return server.phase;
}

export function uptime(sec) {
  const s = Math.max(0, Math.floor(sec || 0));
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
  return h ? `${h} h ${m} min` : m ? `${m} min` : `${s} s`;
}

/** The ring: a full circle in the phase's colour, turning while something is under way. */
const StateRing = memo(function StateRing({phase}) {
  const color = RING[phase] || COLOR.muted;
  const busy = phase === 'starting' || phase === 'patching';
  return (
    <View className="w-[132px] h-[132px] items-center justify-center">
      <View className="absolute inset-0">
        <Svg width={px(132)} height={px(132)} viewBox="0 0 132 132">
          <Circle cx={66} cy={66} r={60} stroke={`${color}33`} strokeWidth={6} fill="none" />
          {busy ? null : <Circle cx={66} cy={66} r={60} stroke={color} strokeWidth={6} fill="none" />}
        </Svg>
      </View>
      {busy ? (
        <View className="absolute inset-0 animate-spin">
          <Svg width={px(132)} height={px(132)} viewBox="0 0 132 132">
            <Path d="M66 6 A60 60 0 0 1 126 66" stroke={color} strokeWidth={6} fill="none" strokeLinecap="round" />
          </Svg>
        </View>
      ) : null}
      <View className="w-[96px] h-[96px] rounded-full items-center justify-center" style={{backgroundColor: `${color}22`}}>
        {busy ? <Spinner size={40} color={color} /> : <Icon name={ICON[phase] || 'power'} size={44} color={phase === 'stopped' ? COLOR.soft : color} />}
      </View>
    </View>
  );
});

function Fact({icon, children, tone, max}) {
  const color = tone === 'bad' ? BAD : tone === 'good' ? GOOD : tone === 'warn' ? WARN : tone === 'accent' ? TINT : COLOR.soft;
  return (
    <View className="flex-row items-center h-[34px] pl-[11px] pr-[14px] gap-[8px] rounded-full bg-ink/55 border border-white/10"
      style={max ? {maxWidth: px(max)} : undefined}>
      {icon ? <Icon name={icon} size={16} color={color} /> : null}
      <Text numberOfLines={1} className="font-semi text-[14px]" style={{color}}>{children}</Text>
    </View>
  );
}

function facts(server) {
  const s = server.status;
  const out = [];
  if (s) {
    out.push({icon: 'server', text: `${GAME.server.name} ${s.version}`});
    out.push({icon: 'clock', text: `up ${uptime(s.uptimeSec)}`});
    if (s.firmware && s.firmware !== 'host') out.push({icon: 'ps5', text: `firmware ${s.firmware}`});
    const value = GAME.state && s.state?.[GAME.state.key];
    if (value && s.game?.running) out.push({icon: 'globe', text: `${GAME.state.label.toLowerCase()} ${value}`, tone: GAME.state.online.test(value) ? 'accent' : null});
    if (s.state?.clientGameVersion) out.push({icon: 'layers', text: `game ${s.state.clientGameVersion}`});
    if (Number(s.state?.laterMissionsHidden) > 0) out.push({icon: 'eyeoff', text: `${s.state.laterMissionsHidden} newer missions hidden`, tone: 'warn'});
  }
  if (GAME.backend && server.backend) {
    out.push(server.backend.up ? {icon: 'layers', text: `${GAME.backend.label} ${server.backend.version || ''}`.trim(), tone: 'good'}
      : {icon: 'layers', text: `${GAME.backend.label} not running`, tone: s ? 'warn' : null});
  }
  if (server.slot && server.slot.state !== 'ok' && server.slot.state !== 'unknown') out.push({icon: 'warning', text: server.slot.text, tone: 'bad'});
  return out.slice(0, 5);
}

function GameCard({server}) {
  const s = server.status || server.lastStatus;
  const g = s?.game;
  const info = g?.info;
  if (!g) {
    // With the server stopped the app looks for the game itself.
    const ids = (s?.installed || []).map(i => i.title);
    // Console storage, then the M.2 SSD expansion slot (/mnt/ext1).
    const here = ids.length ? ids : GAME.titles.map(t => t.id).filter(id => ['/user/app', '/system_ex/app', '/mnt/ext1/user/app'].some(root => FileSystem.exists(`${root}/${id}`)));
    const label = here.length ? GAME.titles.find(t => t.id === here[0])?.label || here[0] : 'No game found';
    return (
      <View className="w-[330px] h-[194px] rounded-2xl bg-ink/45 border border-white/10 p-[20px] justify-between">
        <Icon name="disc" size={30} color={here.length ? TINT : COLOR.muted} />
        <View className="gap-[10px]">
          <Text numberOfLines={2} className="font-heavy text-[18px] text-snow leading-[23px]">{label}</Text>
          {here.length ? <View className="flex-row"><Fact icon="check" tone="good">{`Installed · ${here[0]}`}</Fact></View> : null}
        </View>
      </View>
    );
  }
  const v = versionCheck(info, s);
  const eboot = ebootCheck(info);
  const label = GAME.titles.find(t => t.id === g.title)?.label || info?.name || g.title;
  return (
    <View className="w-[330px] h-[194px] rounded-2xl bg-ink/45 border border-white/10 p-[20px] gap-[10px]">
      <View className="flex-row items-center gap-[10px]">
        <View className="w-[10px] h-[10px] rounded-full" style={{backgroundColor: g.running ? GOOD : g.crashed ? BAD : COLOR.muted}} />
        <Text className="font-semi text-[13px] text-muted">{g.running ? 'Running' : g.crashed ? 'Crashed' : 'Closed'}{` · ${g.title}`}</Text>
      </View>
      <Text numberOfLines={2} className="font-heavy text-[18px] text-snow leading-[23px]">{label}</Text>
      <View className="flex-row flex-wrap gap-[8px]">
        {info ? <Fact icon={v.supported ? 'check' : v.supported === false ? 'warning' : 'clock'} tone={v.supported ? 'good' : v.supported === false ? 'bad' : null} max={290}>{v.text}</Fact> : <Fact icon="clock">Reading the game</Fact>}
        {info?.region ? <Fact icon="globe">{info.region}</Fact> : null}
        {info?.kind && info.kind !== 'unknown' ? <Fact icon={info.kind === 'disc' ? 'disc' : info.kind === 'dump' ? 'folder' : 'download'}>{info.kind}</Fact> : null}
        {eboot && !eboot.retail ? <Fact icon="warning" tone="warn" max={290}>{eboot.text}</Fact> : null}
      </View>
    </View>
  );
}

function Hero({server}) {
  const phase = shownPhase(server);
  const list = facts(server);
  return (
    <View className="rounded-3xl bg-panel/75 border border-white/10 overflow-hidden h-[236px] flex-row items-center px-[30px] gap-[30px]">
      <StateRing phase={phase} />
      <View className="flex-1 gap-[16px]">
        <Text numberOfLines={1} className="font-display text-[40px] text-snow tracking-[-0.5px]">{TITLE[phase]}</Text>
        <View className="flex-row flex-wrap gap-[8px]">
          {list.map(f => <Fact key={f.text} icon={f.icon} tone={f.tone}>{f.text}</Fact>)}
        </View>
      </View>
      <GameCard server={server} />
    </View>
  );
}

// --- the tiles -----------------------------------------------------------------------------------

function ActionTile({server, onPress}) {
  const [focused, setFocused] = useState(false);
  const up = server.up;
  const busy = server.starting || server.busy;
  useHalo('action', up ? BAD : ACCENT, 24);
  const look = up
    ? {backgroundColor: focused ? COLOR.lifted : COLOR.raised, borderWidth: px(2), borderColor: focused ? BAD : '#5a2a30'}
    : {backgroundGradient: washGradient(125, focused)};
  const label = server.busy ? `Downloading ${server.busy.total ? `${Math.round((server.busy.received / server.busy.total) * 100)}%` : ''}`
    : server.starting ? 'Starting' : up ? 'Stop the server' : 'Start the server';
  return (
    <View focusKey="action" onPress={busy ? undefined : onPress} onFocus={() => setFocused(true)} onBlur={() => setFocused(false)}
      className="w-[360px] h-[184px] rounded-3xl p-[26px] justify-between" style={look}>
      {up
        ? <View className="w-[56px] h-[56px] rounded-full items-center justify-center" style={{backgroundColor: `${BAD}33`}}>
            <View className="w-[22px] h-[22px] rounded-[5px]" style={{backgroundColor: BAD}} />
          </View>
        : busy ? <View className="w-[52px] h-[52px] items-center justify-center"><Spinner size={44} color={ON_ACCENT} /></View>
          : <Icon name="power" size={52} color={ON_ACCENT} />}
      <Text className="font-display text-[30px] tracking-[-0.3px]" style={{color: up ? COLOR.white : ON_ACCENT}}>{label}</Text>
      {focused ? <FocusLight color="#ffffff" radius={px(24)} /> : null}
    </View>
  );
}

/** Which title Start the game opens: the one installed here, else the first this server knows. */
export function launchTitle(status) {
  const installed = status?.installed || [];
  return installed[0]?.title || null;
}

function GameTile({server, onPress}) {
  const [focused, setFocused] = useState(false);
  useHalo('start-game', ACCENT2, 24);
  const s = server.status;
  const title = launchTitle(s);
  const running = s?.game?.running;
  const ready = server.phase === 'waiting' && title;
  const why = !server.up ? 'Start the server first' : running ? 'The game is running' : !title ? 'The game isn\'t installed here' : '';
  return (
    <View focusKey="start-game" onPress={ready ? onPress : undefined} onFocus={() => setFocused(true)} onBlur={() => setFocused(false)}
      className="w-[360px] h-[184px] rounded-3xl bg-panel/75 border-2 border-white/10 focused:border-snow p-[26px] justify-between">
      <Icon name="play" size={34} color={ready ? TINT : COLOR.muted} />
      <View className="gap-[4px]">
        <Text className={ready ? 'font-display text-[30px] text-snow' : 'font-display text-[30px] text-muted'}>Start the game</Text>
        <Text numberOfLines={1} className="font-semi text-[15px] text-soft">{why || GAME.titles.find(t => t.id === title)?.label || title}</Text>
      </View>
      {focused && ready ? <FocusLight color={ACCENT_HI} radius={px(24)} /> : null}
    </View>
  );
}

function LookTile({server, onGo}) {
  useHalo('look', ACCENT, 24);
  const s = server.status || server.lastStatus;
  const warnings = s?.warnings || [];
  const reqs = (s?.requests || []).slice(-3).reverse();
  if (warnings.length) {
    return (
      <View focusKey="look" onPress={() => onGo('report')}
        className="flex-1 h-[184px] rounded-3xl bg-panel/75 border-2 border-white/10 focused:border-snow px-[24px] py-[20px] gap-[10px]">
        <View className="flex-row items-center gap-[10px]">
          <Icon name="warning" size={22} color={BAD} />
          <Text className="font-heavy text-[17px] text-snow">{warnings.length === 1 ? '1 warning' : `${warnings.length} warnings`}</Text>
        </View>
        {warnings.slice(-3).reverse().map(w => (
          <Text key={w} numberOfLines={2} className="font-mid text-[14px] text-soft leading-[19px]">{w}</Text>
        ))}
      </View>
    );
  }
  return (
    <View focusKey="look" onPress={() => onGo('activity')}
      className="flex-1 h-[184px] rounded-3xl bg-panel/75 border-2 border-white/10 focused:border-snow px-[24px] py-[20px] gap-[12px]">
      <View className="flex-row items-center gap-[10px]">
        <Icon name="stats" size={22} color={TINT} />
        <Text className="font-heavy text-[17px] text-snow">Last requests</Text>
      </View>
      {reqs.length ? reqs.map((r, i) => (
        <View key={`${r.at}${i}`} className="flex-row items-center gap-[10px]">
          <Text className="font-heavy text-[13px] w-[34px]" style={{color: r.status >= 400 ? BAD : GOOD}}>{String(r.status)}</Text>
          <Text numberOfLines={1} className="flex-1 font-mid text-[14px] text-soft">{r.path.split('?')[0]}</Text>
        </View>
      )) : <Text className="font-mid text-[14px] text-muted">None from the game yet</Text>}
    </View>
  );
}

export function ServerScreen({server, onGo, onStartGame}) {
  const toggle = () => (server.up ? server.stop() : server.start());
  return (
    <View className="absolute inset-0 gap-[22px]">
      <motion.View variants={rise}>
        <Hero server={server} />
      </motion.View>
      <motion.View variants={rise} className="flex-row gap-[22px]">
        <ActionTile server={server} onPress={toggle} />
        <GameTile server={server} onPress={onStartGame} />
        <LookTile server={server} onGo={onGo} />
      </motion.View>
    </View>
  );
}
