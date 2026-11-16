// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// Imperative focus without re-rendering screens: useFocus() re-renders its
// caller on every move, so only this null component calls it.
import {useFocus} from '@ps5-react/core';

const bridge = {focus: () => false, key: null};

export function FocusBridge() {
  const {focusedKey, focus} = useFocus();
  bridge.focus = focus;
  bridge.key = focusedKey;
  return null;
}

export const focusKey = key => bridge.focus(key);
export const focusedKey = () => bridge.key;
