// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// 007 First Light Online: what the shared app needs to know about this server (tools/stamp.py copies it in).
export const GAME = {
  id: 'bond',
  name: '007 First Light Online',
  word: '007',
  repo: '007-First-Light-PS5',
  // Whose work is in the server: first in Settings, about (AGPL-3.0).
  credit: 'With code from Octopussy by The Peacock Project, AGPL-3.0 (github.com/thepeacockproject/Octopussy). Not affiliated with or endorsed by them.',
  report: '007',
  version: '0.4.1',
  app: '0.4.2',  // the app's own version, when only the app changed since the server's
  colors: {accent: '#c9a24c', hi: '#f3d27c', deep: '#6b4e17', tint: '#f3dfa6', onAccent: '#14100a',
    wash: ['#f0cd72', '#a87a25'], ink: '#08080a', panel: '#141418', raised: '#1c1c21', lifted: '#26262c',
    line: '#36363e', muted: '#9d9a92', soft: '#ded7c7', snow: '#f7f3ea'},
  server: {name: 'bond-server', port: 8007, slot: 'bond-server'},
  backend: null,
  titles: [{id: 'PPSA11386', label: '007 First Light'}],
  builds: ['01.018.000'],
  buildNote: {'01.000.000': 'the disc version stays offline: install the update'},
  state: {key: 'onlineState', label: 'Online state', online: /ONLINE|CONNECTED|READY/i},
  problems: [
    {key: 'connect', label: 'Can\'t connect', icon: 'globe'},
    {key: 'locked', label: 'TacSim or challenges locked', icon: 'lock'},
    {key: 'missing', label: 'Missing pictures or names', icon: 'image'},
    {key: 'crash', label: 'The game crashes', icon: 'warning'},
    {key: 'start', label: 'The server doesn\'t start', icon: 'power'},
    {key: 'other', label: 'Something else', icon: 'question'},
  ],
  extraFiles: [{name: 'profiles.json', from: 'server', file: 'profiles.json', label: 'Profiles', tail: 256 * 1024}],
  knownEboots: {},
};
