// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The app's own choices, and the server's config.ini lines the app can change (lan_access, log_level).
import {FileSystem} from '@ps5-react/core';
import {GAME} from '../../game.js';

const FILE = `${FileSystem.dataDir}/settings.json`;
export const DEFAULTS = {startGame: true};

export function loadPrefs() {
  try { return {...DEFAULTS, ...JSON.parse(FileSystem.readFile(FILE))}; } catch { return DEFAULTS; }
}

export function savePrefs(prefs) {
  try { FileSystem.writeFile(FILE, JSON.stringify(prefs), {sync: true}); } catch (error) { console.warn(`prefs: ${error.message}`); }
}

// The server's data folder on the console (its config.ini is read at start).
export const SERVER_DIR = `/data/${GAME.server.name}`;

/** A key's value in config.ini, or the fallback. */
export function configValue(key, fallback = '', dir = SERVER_DIR) {
  try {
    const m = new RegExp(`^\\s*${key}\\s*=\\s*(\\S+)`, 'm').exec(FileSystem.readFile(`${dir}/config.ini`));
    return m ? m[1] : fallback;
  } catch { return fallback; }
}

/** Sets key = value in config.ini (added when missing). The server reads it when it next starts. */
export function setConfigValue(key, value, dir = SERVER_DIR) {
  const CONFIG = `${dir}/config.ini`;
  let text = '';
  try { text = FileSystem.readFile(CONFIG); } catch { FileSystem.mkdir(dir, {recursive: true}); }
  const re = new RegExp(`^\\s*${key}\\s*=.*$`, 'm');
  text = re.test(text) ? text.replace(re, `${key} = ${value}`) : `${text}${text && !text.endsWith('\n') ? '\n' : ''}${key} = ${value}\n`;
  FileSystem.writeFile(`${CONFIG}.tmp`, text, {sync: true});
  FileSystem.rename(`${CONFIG}.tmp`, CONFIG);
}
