// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// Text entry with the controller (Ghost VR's and Ghost Play's keyboard), over the screen: a field above
// a key grid. Triangle deletes, R2 adds a space, L1/R1 move the cursor, Options finishes, Circle cancels.
import {memo, useCallback, useRef, useState} from 'react';
import {View, Text, FocusScope} from '@ps5-react/core';
import {Icon} from './kit.jsx';
import {Hints} from '../../ui.jsx';
import {COLOR, px} from '../theme.js';

const LETTERS = ['1234567890', 'qwertyuiop', 'asdfghjkl\'', 'zxcvbnm,.-'];
const SYMBOLS = ['1234567890', '!@#$%^&*()', '-_=+[]{};:', '/\\?<>|~`"\''];
const KEY_W = 82, GAP = 8;

const Key = memo(function Key({label, icon, id, width = KEY_W, onPress, onKey, active, autoFocus}) {
  const [focused, setFocused] = useState(false);
  const press = useCallback(() => (onKey ? onKey(label) : onPress?.()), [onKey, onPress, label]);
  const lit = focused || active;
  return (
    <View onPress={press} autoFocus={autoFocus} focusKey={`key:${id || label || icon}`} onFocus={() => setFocused(true)} onBlur={() => setFocused(false)}
      className={active && !focused
        ? 'h-[54px] rounded-xl bg-raised border-2 border-accent items-center justify-center'
        : 'h-[54px] rounded-xl bg-panel border-2 border-line items-center justify-center focused:bg-accent focused:border-accent-hi'}
      style={{width: px(width)}}>
      {icon ? <Icon name={icon} size={22} color={lit ? COLOR.white : COLOR.soft} />
        : <Text className={focused ? 'font-heavy text-[20px] text-white' : 'font-semi text-[20px] text-soft'}>{label}</Text>}
    </View>
  );
});

export function Keyboard({title, value: initial = '', placeholder = '', max = 600, onDone, onCancel}) {
  const [value, setValue] = useState(initial);
  const [cursor, setCursor] = useState(initial.length);
  const [shift, setShift] = useState(false);
  const [symbols, setSymbols] = useState(false);

  const insert = useCallback(text => {
    setValue(v => (v.length + text.length > max ? v : v.slice(0, cursor) + text + v.slice(cursor)));
    setCursor(c => c + text.length);
    setShift(false);
  }, [cursor, max]);
  const erase = useCallback(() => {
    if (!cursor) return;
    setValue(v => v.slice(0, cursor - 1) + v.slice(cursor));
    setCursor(c => c - 1);
  }, [cursor]);
  const insertRef = useRef(insert);
  insertRef.current = insert;
  const onKey = useCallback(text => insertRef.current(text), []);
  const done = useCallback(() => onDone(value.trim()), [onDone, value]);

  const onAction = useCallback(action => {
    if (action === 'triangle') { erase(); return true; }
    if (action === 'r2') { insert(' '); return true; }
    if (action === 'l1') { setCursor(c => Math.max(0, c - 1)); return true; }
    if (action === 'r1') { setCursor(c => Math.min(value.length, c + 1)); return true; }
    if (action === 'options') { done(); return true; }
    return false;
  }, [erase, insert, value.length, done]);

  const rows = symbols ? SYMBOLS : LETTERS;
  const width = 10 * KEY_W + 9 * GAP;
  // The field shows the end of a long note, where the cursor usually is.
  const before = value.slice(0, cursor), after = value.slice(cursor);
  const shownBefore = before.length > 62 ? `…${before.slice(-62)}` : before;
  return (
    <FocusScope autoFocus trap focusKey="keyboard" onBack={() => { onCancel(); return true; }} onAction={onAction}>
      <View className="absolute inset-0 bg-ink/95 items-center">
        <View style={{width: px(width), marginTop: px(70)}} className="gap-[14px]">
          <Text className="font-heavy text-[26px] text-snow">{title}</Text>
          <View className="h-[64px] rounded-2xl bg-panel border-2 border-accent flex-row items-center px-[20px]">
            <Text numberOfLines={1} className="font-semi text-[22px] text-snow">{shownBefore}</Text>
            <View className="w-[3px] h-[30px] bg-accent-hi mx-[2px]" />
            <Text numberOfLines={1} className="font-semi text-[22px] text-snow">{after}</Text>
            {!value ? <Text className="font-mid text-[20px] text-muted">{placeholder}</Text> : null}
          </View>
          <View style={{gap: px(GAP)}}>
            {rows.map((row, r) => (
              <View key={r} className="flex-row" style={{gap: px(GAP)}}>
                {[...row].map((ch, i) => {
                  const out = shift ? ch.toUpperCase() : ch;
                  return <Key key={i} label={out} autoFocus={r === 1 && i === 0} onKey={onKey} />;
                })}
              </View>
            ))}
            <View className="flex-row" style={{gap: px(GAP)}}>
              <Key label={shift ? 'ABC' : 'abc'} active={shift} width={KEY_W + 30} onPress={() => setShift(s => !s)} />
              <Key label={symbols ? 'ABC' : '#+='} width={KEY_W + 30} onPress={() => setSymbols(s => !s)} />
              <Key icon="space" width={KEY_W * 3 + GAP * 2 + 20} onPress={() => insert(' ')} />
              <Key icon="backspace" width={KEY_W + 30} onPress={erase} />
              <Key icon="check" width={KEY_W * 2 + GAP + 50} active onPress={done} />
            </View>
          </View>
          <View className="items-end mt-[10px]">
            <Hints items={[['triangle', 'Delete'], ['r2', 'Space'], ['shoulders', 'Cursor'], ['options', 'Done'], ['circle', 'Cancel']]} />
          </View>
        </View>
      </View>
    </FocusScope>
  );
}
