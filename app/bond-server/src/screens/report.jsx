// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// Report: what went wrong (one of the game's problems), a note typed with the controller, and what the
// report carries, each file with its size and a toggle (the server's status always goes). Send gathers
// them on the console and posts them to theghostonline.dev; the report's number comes back to quote.
import {useEffect, useState} from 'react';
import {View, Text, FocusScope, motion} from '@ps5-react/core';
import {Button, Icon, Spinner} from '../ui/kit.jsx';
import {useHalo} from '../ui/stage.jsx';
import {rise} from '../../ui.jsx';
import {GAME} from '../../game.js';
import {REPORTS_PAGE, collect, onEbootUpload, reportGame, reportItems, sendReport} from '../data/report.js';
import {ACCENT, BAD, COLOR, GOOD, ON_ACCENT, TINT, px, washGradient} from '../theme.js';

// What the sent card says about the game's eboot.bin, which goes after the report when it was asked for.
const ebootLine = e => (e.step === 'sending' ? `Sending the game's eboot.bin: ${Math.floor(100 * e.at / e.bytes)}%. You can leave this screen.`
  : e.step === 'sent' ? 'The game\'s eboot.bin is sent too.'
    : e.step === 'kept' ? 'theghostonline.dev has this game version\'s eboot.bin already.'
      : `The game's eboot.bin didn't go: ${e.error}. Send the report again later.`);

const size = n => (n >= 1048576 ? `${(n / 1048576).toFixed(1)} MB` : n >= 1024 ? `${Math.round(n / 1024)} KB` : `${n} B`);

function Problem({problem, chosen, onPick}) {
  useHalo(`problem:${problem.key}`, ACCENT, 16);
  return (
    <View focusKey={`problem:${problem.key}`} onPress={() => onPick(problem.key)}
      className="flex-row items-center h-[50px] px-[18px] gap-[14px] rounded-2xl bg-panel/70 border-2 border-white/10 focused:border-snow">
      <Icon name={problem.icon} size={20} color={chosen ? TINT : COLOR.soft} />
      <Text className={chosen ? 'flex-1 font-semi text-[16px] text-snow' : 'flex-1 font-semi text-[16px] text-soft'}>{problem.label}</Text>
      <View className="w-[24px] h-[24px] rounded-full border-2 items-center justify-center" style={{borderColor: chosen ? ACCENT : COLOR.line}}>
        {chosen ? <View className="w-[12px] h-[12px] rounded-full" style={{backgroundColor: ACCENT}} /> : null}
      </View>
    </View>
  );
}

function Item({item, on, bytes, onToggle}) {
  return (
    <View focusKey={`item:${item.key}`} onPress={item.fixed ? undefined : () => onToggle(item.key)}
      className="flex-row items-center h-[36px] px-[14px] gap-[12px] rounded-xl border-2 border-transparent focused:border-snow">
      <View className="w-[22px] h-[22px] rounded-md items-center justify-center"
        style={on ? {backgroundGradient: washGradient(135)} : {borderWidth: px(2), borderColor: COLOR.line}}>
        {on ? <Icon name="check" size={14} color={ON_ACCENT} /> : null}
      </View>
      <Text className={on ? 'flex-1 font-semi text-[15px] text-snow' : 'flex-1 font-semi text-[15px] text-muted'}>{item.label}</Text>
      <Text className="font-mid text-[13px] text-muted">{bytes == null ? '' : bytes < 0 ? 'none' : size(bytes)}</Text>
    </View>
  );
}

export function ReportScreen({server, onAskText, show}) {
  const [problem, setProblem] = useState(null);
  const [note, setNote] = useState('');
  const [off, setOff] = useState(() => new Set());
  const [sizes, setSizes] = useState({});
  const [state, setState] = useState({step: 'idle'});   // idle | sending | sent {id} | failed {error}
  const [eboot, setEboot] = useState(null);   // the eboot.bin upload after the report, when it was asked for
  const items = reportItems(server);
  const game = reportGame(server.status || server.lastStatus);
  useEffect(() => onEbootUpload(setEboot), []);

  // Sizes once, in the background, so the list says what each file weighs before sending.
  useEffect(() => {
    let alive = true;
    (async () => {
      for (const item of items) {
        try { const t = await item.fetch(); if (!alive) return; setSizes(s => ({...s, [item.key]: t ? t.length : -1})); }
        catch { if (alive) setSizes(s => ({...s, [item.key]: -1})); }
      }
    })();
    return () => { alive = false; };
  }, [server.up]); // eslint-disable-line react-hooks/exhaustive-deps

  const toggle = key => setOff(prev => { const next = new Set(prev); if (next.has(key)) next.delete(key); else next.add(key); return next; });
  const editNote = async () => { const text = await onAskText({title: 'What happened?', value: note, placeholder: 'What you did and what you saw'}); if (text != null) setNote(text); };
  const send = async () => {
    if (!problem) { show('Pick what went wrong first'); return; }
    setState({step: 'sending'});
    try {
      const chosen = new Set(items.filter(i => !off.has(i.key)).map(i => i.key));
      const logs = await collect(items, chosen);
      const id = await sendReport({problem, note, logs, server});
      setState({step: 'sent', id});
    } catch (error) {
      setState({step: 'failed', error: error.message});
    }
  };

  return (
    <View className="absolute inset-0 flex-row gap-[28px]">
      <motion.View variants={rise} className="w-[560px] gap-[10px]">
        <View className="flex-row items-center gap-[10px] h-[34px]">
          <Text className="font-heavy text-[20px] text-snow">What went wrong?</Text>
          <View className="flex-1" />
          <Text numberOfLines={1} className="font-semi text-[14px] text-muted">{`${game.name}${game.version ? ` ${game.version}` : ''}`}</Text>
        </View>
        <FocusScope restoreFocus={false}>
          <View className="gap-[8px]">
            {GAME.problems.map(p => <Problem key={p.key} problem={p} chosen={problem === p.key} onPick={setProblem} />)}
          </View>
        </FocusScope>
        <View focusKey="report:note" onPress={editNote}
          className="flex-row items-center min-h-[58px] px-[18px] py-[12px] gap-[14px] rounded-2xl bg-panel/70 border-2 border-white/10 focused:border-snow">
          <Icon name="subs" size={20} color={COLOR.soft} />
          <Text numberOfLines={2} className={note ? 'flex-1 font-mid text-[15px] text-snow leading-[20px]' : 'flex-1 font-semi text-[16px] text-muted'}>{note || 'Add a note'}</Text>
        </View>
      </motion.View>
      <motion.View variants={rise} className="flex-1 gap-[16px]">
        <View className="rounded-3xl bg-panel/75 border border-white/10 overflow-hidden px-[14px] py-[14px] gap-[2px]">
          {items.map(item => <Item key={item.key} item={item} on={item.fixed || !off.has(item.key)} bytes={item.bytes ?? sizes[item.key]} onToggle={toggle} />)}
        </View>
        {state.step === 'sent' ? (
          <View className="rounded-3xl border-2 px-[24px] py-[18px] gap-[6px]" style={{borderColor: `${GOOD}88`, backgroundColor: `${GOOD}1a`}}>
            <View className="flex-row items-center gap-[12px]">
              <Icon name="check" size={22} color={GOOD} />
              <Text className="font-display text-[26px] text-snow">{`Report ${state.id}`}</Text>
            </View>
            <Text className="font-mid text-[15px] text-soft">{`Quote it on Discord. Status at ${REPORTS_PAGE}`}</Text>
            {eboot ? <Text numberOfLines={2} className="font-mid text-[14px] text-muted">{ebootLine(eboot)}</Text> : null}
          </View>
        ) : (
          <View className="flex-row items-center gap-[16px]">
            <Button primary big icon={state.step === 'sending' ? null : 'share'} label={state.step === 'sending' ? 'Sending' : 'Send report'}
              focusKey="report:send" onPress={state.step === 'sending' ? undefined : send} />
            {state.step === 'sending' ? <Spinner /> : null}
            {state.step === 'failed' ? <Text numberOfLines={2} className="flex-1 font-semi text-[14px]" style={{color: BAD}}>{state.error}</Text> : null}
          </View>
        )}
      </motion.View>
    </View>
  );
}
