// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The app's own log: what it did (starts, downloads, reports), kept for the next report.
import {FileSystem} from '@ps5-react/core';

const FILE = `${FileSystem.dataDir}/app.log`;
const MAX = 256 * 1024;
let lines = [];

export function note(text) {
  const line = `${new Date().toISOString()} ${text}`;
  console.log(line);
  lines.push(line);
  if (lines.length > 400) lines = lines.slice(-300);
  try {
    const st = FileSystem.stat(FILE);
    if (st && st.size > MAX) {
      if (FileSystem.exists(`${FILE}.1`)) FileSystem.remove(`${FILE}.1`);
      FileSystem.rename(FILE, `${FILE}.1`);
    }
    FileSystem.appendFile(FILE, `${line}\n`);
  } catch { /* the console log has it */ }
}

/** This run's notes, newest last. */
export const notes = () => lines.slice();

/** The app's log file (this run and the ones before), for a report. */
export function appLog() {
  try { return FileSystem.readFile(FILE).slice(-128 * 1024); } catch { return lines.join('\n'); }
}
