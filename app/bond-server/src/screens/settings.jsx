// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// Settings: one segmented control per choice (Ghost Stream's rows), and beside them the versions, the
// update check and the licences. Start with the console is Payload Manager's boot list; LAN access and
// log detail are the server's config.ini, read when it next starts.
import {useEffect, useState} from 'react';
import {View, Text, motion} from '@ps5-react/core';
import {Button, Icon, Segmented, Spinner} from '../ui/kit.jsx';
import {rise} from '../../ui.jsx';
import {GAME} from '../../game.js';
import {autoloads, pmStatus, setAutoload} from '../data/pm.js';
import {configValue, setConfigValue} from '../data/prefs.js';
import {APP, RELEASES, compareVersions, latestRelease} from '../data/release.js';
import {COLOR, GOOD, TINT, WARN} from '../theme.js';

const ROWS = [
  {key: 'boot', label: 'Start with the console', icon: 'power', width: 92, options: [{value: true, seg: 'On'}, {value: false, seg: 'Off'}]},
  {key: 'lan', label: 'LAN access', icon: 'globe', width: 150, options: [{value: 'health', seg: 'This console'}, {value: 'full', seg: 'Whole network'}]},
  {key: 'log', label: 'Log detail', icon: 'file', width: 120, options: [{value: 'info', seg: 'Normal'}, {value: 'debug', seg: 'Everything'}]},
  {key: 'autoGame', label: 'Start the game too', icon: 'play', width: 92, options: [{value: true, seg: 'On'}, {value: false, seg: 'Off'}]},
];

const ABOUT = {
  boot: 'Payload Manager loads the server when the console starts.',
  lan: 'Whole network lets a PC on your network use the server too. The server reads it when it starts.',
  log: 'Everything adds the patcher\'s small steps. The log keeps its size in check either way.',
  autoGame: 'Start the server opens the game as soon as the server is ready for it.',
};

function Row({row, value, onPick, onFocusRow}) {
  return (
    <View className="flex-row items-center h-[58px] px-[20px] gap-[14px] rounded-2xl bg-panel/70 border border-white/10">
      <Icon name={row.icon} size={20} color={COLOR.soft} />
      <Text className="w-[200px] font-semi text-[16px] text-snow">{row.label}</Text>
      <Segmented options={row.options} value={value} width={row.width} keyPrefix={`setting:${row.key}`}
        onPick={v => onPick(row.key, v)} onFocusAny={() => onFocusRow(row.key)} />
    </View>
  );
}

function Line({label, value, tone}) {
  return (
    <View className="flex-row items-center justify-between h-[30px]">
      <Text className="font-semi text-[14px] text-muted">{label}</Text>
      <Text numberOfLines={1} className="font-semi text-[14px]" style={{color: tone === 'good' ? GOOD : tone === 'warn' ? WARN : COLOR.snow}}>{value}</Text>
    </View>
  );
}

export function SettingsScreen({server, prefs, onPrefs, show}) {
  const [rowKey, setRowKey] = useState('boot');
  const [values, setValues] = useState(() => ({boot: autoloads(GAME.server.slot), lan: configValue('lan_access', 'health'),
    log: configValue('log_level', 'info'), autoGame: prefs.startGame}));
  const [pm, setPm] = useState(null);
  const [update, setUpdate] = useState({step: 'idle'});

  useEffect(() => { pmStatus().then(setPm); }, []);

  const pick = (key, value) => {
    if (values[key] === value) return;
    try {
      if (key === 'boot') { if (!setAutoload(GAME.server.slot, value)) { show('Payload Manager\'s boot list isn\'t on this console'); return; } }
      if (key === 'lan') {
        setConfigValue('lan_access', value);
        if (GAME.backend) setConfigValue('lan_access', value, `/data/${GAME.backend.name}`);
      }
      if (key === 'log') setConfigValue('log_level', value);
      if (key === 'autoGame') onPrefs({...prefs, startGame: value});
      if ((key === 'lan' || key === 'log') && server.up) show('Stop and start the server to use it');
      setValues(v => ({...v, [key]: value}));
    } catch (error) {
      show(`Not saved: ${error.message}`);
    }
  };

  const check = async () => {
    setUpdate({step: 'checking'});
    try {
      const rel = await latestRelease(true);
      const newer = compareVersions(rel.version, APP) > 0;
      setUpdate({step: 'done', version: rel.version, newer});
    } catch (error) {
      setUpdate({step: 'failed', error: error.message});
    }
  };

  const s = server.status;
  return (
    <View className="absolute inset-0 flex-row gap-[40px]">
      <View className="w-[640px] gap-[10px] pt-[8px]">
        {ROWS.map(row => (
          <motion.View key={row.key} variants={rise}>
            <Row row={row} value={values[row.key]} onPick={pick} onFocusRow={setRowKey} />
          </motion.View>
        ))}
        <motion.View variants={rise} className="pt-[10px]">
          <Text className="font-mid text-[15px] text-soft leading-[22px]">{ABOUT[rowKey]}</Text>
        </motion.View>
      </View>
      <motion.View variants={rise} className="flex-1 gap-[16px] pt-[8px]">
        <View className="rounded-3xl bg-panel/75 border border-white/10 overflow-hidden px-[24px] py-[18px] gap-[2px]">
          <Line label="This app" value={APP} />
          <Line label={GAME.server.name} value={s ? s.version : server.slot?.slot?.file || 'not running'} />
          {GAME.backend ? <Line label={GAME.backend.name} value={server.backend?.up ? server.backend.version : 'not running'} /> : null}
          <Line label="Payload Manager" value={pm ? (pm.running ? pm.version || 'running' : pm.installed ? 'not answering' : 'not installed') : '…'}
            tone={pm && !pm.running ? 'warn' : null} />
          {s?.firmware && s.firmware !== 'host' ? <Line label="Firmware" value={s.firmware} /> : null}
        </View>
        <View className="flex-row items-center gap-[14px]">
          <Button icon="refresh" label="Check for updates" focusKey="settings:update" onPress={update.step === 'checking' ? undefined : check} />
          {update.step === 'checking' ? <Spinner size={24} /> : null}
          {update.step === 'done' ? (
            <View className="flex-row items-center gap-[8px]">
              <Icon name={update.newer ? 'download' : 'check'} size={18} color={update.newer ? TINT : GOOD} />
              <Text className="font-semi text-[15px] text-snow">{update.newer ? `${update.version} is out` : 'Up to date'}</Text>
            </View>
          ) : null}
          {update.step === 'failed' ? <Text numberOfLines={1} className="flex-1 font-semi text-[14px] text-muted">{update.error}</Text> : null}
        </View>
        {update.newer ? <Text className="font-mid text-[14px] text-soft">{`Get it in Ghost Launcher or from ${RELEASES.replace('https://', '')}`}</Text> : null}
        <View className="flex-1" />
        <View className="gap-[4px]">
          {GAME.credit ? <Text className="font-semi text-[13px] text-soft leading-[18px] pb-[2px]">{GAME.credit}</Text> : null}
          <Text className="font-mid text-[12px] text-muted leading-[17px]">{`App GPL-3.0, server AGPL-3.0. The source of this version: github.com/theghostonline1/${GAME.repo}/tree/v${APP}`}</Text>
          <Text className="font-mid text-[12px] text-muted leading-[17px]">PS5 React, created by half144 and PS5 React contributors (github.com/half144/ps5-react).</Text>
          <Text className="font-mid text-[12px] text-muted leading-[17px]">Inter and Archivo fonts: SIL Open Font License.</Text>
        </View>
      </motion.View>
    </View>
  );
}
