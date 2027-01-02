// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// "Report not working": everything that shows why, gathered on the console and sent to theghostonline.dev
// (the log site, /srv). A report alone has to show the cause (research/server-apps/ERRORS-AND-LOGS.md):
// the server's /__status (game, version, mount, eboot hash, patcher timeline, per-site results, last
// requests, warnings), its log and the run before, the kernel's lines, a crash record, this app's log,
// Payload Manager's copy of the ELF against the release, the game's param.json, and eboot.txt (the
// eboot.bin the game ran: the log site asks for the file itself when it doesn't have that build yet, so a
// new game version can be ported from it, and the app sends it on in parts from the server's /__eboot).
import {FileSystem, Http} from '@ps5-react/core';
import {GAME} from '../../game.js';
import {appLog, note} from './notes.js';
import {AUTOLOAD, pmStatus} from './pm.js';
import {checkSlot} from './release.js';
import {BACKEND, SERVER, call} from './server.js';
import {request} from './net.js';
import {SERVER_DIR} from './prefs.js';

// A test build can point at another log site with <data>/log-site.txt (the Mac preview's local one).
const override = () => { try { return FileSystem.readFile(`${FileSystem.dataDir}/log-site.txt`).trim(); } catch { return ''; } };
export const LOG_SITE = override() || 'https://theghostonline.dev/srv/v1';
export const REPORTS_PAGE = 'theghostonline.dev/srv';
const ID_FILE = `${FileSystem.dataDir}/console-id`;
const LOG_TAIL = 384 * 1024;

export function consoleId() {
  try {
    const id = FileSystem.readFile(ID_FILE).trim();
    if (/^[0-9a-f]{32}$/.test(id)) return id;
  } catch { /* first time */ }
  const id = Array.from({length: 32}, () => Math.floor(Math.random() * 16).toString(16)).join('');
  try { FileSystem.writeFile(ID_FILE, id, {sync: true}); } catch { /* sent without one */ }
  return id;
}

const readText = (path, max = 64 * 1024) => {
  try { const t = FileSystem.readFile(path); return t.length > max ? t.slice(-max) : t; } catch { return null; }
};

/** The game this report is about: the running one, else the last one seen, else the first installed. */
export function reportGame(status) {
  const g = status?.game;
  const title = g?.title || status?.installed?.[0]?.title || GAME.titles[0].id;
  return {title, version: g?.info?.contentVersion || '', name: GAME.titles.find(t => t.id === title)?.label || title};
}

/** eboot.txt: the eboot.bin the game ran, as the server's status saw it (sha256 from diag.c), or null. */
export function ebootText(status) {
  const g = status?.game, e = g?.info?.eboot;
  if (!g?.title || !e?.sha256 || !e.size) return null;
  return `title ${g.title}\nversion ${g.info.contentVersion || ''}\nbytes ${e.size}\nsha256 ${e.sha256}\nmagic ${e.magic || ''}\npath ${e.path}\n`;
}

/** What the report can carry, in the order the Report screen lists them. fetch() gives the text or null;
 * bytes, when set, is what the item weighs on its way (the eboot.bin, sent after the report). */
export function reportItems(server) {
  const status = server.status || server.lastStatus;
  // The last start's record, else the newest one the server keeps: a start that worked may have followed the crash.
  const crash = status?.game?.crashFile || status?.lastCrash?.file;
  const title = reportGame(status).title;
  const items = [
    {key: 'status.json', label: 'Server status', icon: 'stats', fixed: true,
      fetch: async () => (status ? JSON.stringify(status, null, 1) : null)},
    {key: 'server.log', label: 'Server log', icon: 'file', fetch: () => call(SERVER, `/__log?tail=${LOG_TAIL}`, {text: true})},
    {key: 'server-previous.log', label: 'Server log, run before', icon: 'file',
      fetch: () => call(SERVER, `/__log?which=previous&tail=${LOG_TAIL / 2}`, {text: true})},
    {key: 'kernel.txt', label: 'Kernel log', icon: 'layers', fetch: async () => {
      const text = await call(SERVER, '/__klog', {text: true});
      return text.length > 160 * 1024 ? text.slice(-160 * 1024) : text;
    }},
  ];
  if (crash) items.push({key: 'crash.txt', label: 'Crash record', icon: 'warning', fetch: () => call(SERVER, `/__file?name=${encodeURIComponent(crash)}`, {text: true})});
  for (const extra of GAME.extraFiles || []) {
    const base = extra.from === 'backend' ? BACKEND : SERVER;
    const path = extra.log ? `/__log?tail=${LOG_TAIL / 2}${extra.log === 'previous' ? '&which=previous' : ''}`
      : `/__file?name=${encodeURIComponent(extra.file)}&tail=${extra.tail || 128 * 1024}`;
    items.push({key: extra.name, label: extra.label, icon: 'file', fetch: () => call(base, path, {text: true})});
  }
  const eboot = status?.game?.info?.eboot;
  if (eboot?.sha256) items.push({key: 'eboot.txt', label: 'The game\'s eboot.bin', icon: 'disc', bytes: eboot.size,
    fetch: async () => ebootText(status)});
  items.push(
    {key: 'game-files.txt', label: 'Game files', icon: 'disc', fetch: async () => gameFiles(title, status)},
    {key: 'payloads.txt', label: 'Payload Manager', icon: 'server', fetch: async () => payloadsText()},
    {key: 'app.log', label: 'This app\'s log', icon: 'phone', fetch: async () => appLog()},
  );
  return items;
}

/** The game's param.json and mount.lnk as the console has them (G6-G8: region, version, folder). */
function gameFiles(title, status) {
  const out = [];
  // The server knows which sandbox the game runs in: _000, or _001 and up when that one is still taken.
  const seen = status?.game?.title === title && status.game.info?.param;
  for (const path of new Set([seen && seen[0] === '/' ? seen : `/mnt/sandbox/${title}_000/app0/sce_sys/param.json`,
    `/system_ex/app/${title}/sce_sys/param.json`, `/user/app/${title}/mount.lnk`])) {
    const text = readText(path, 32 * 1024);
    if (text != null) out.push(`== ${path}\n${text.trim()}`);
  }
  return out.length ? out.join('\n\n') : `no param.json for ${title} on this console`;
}

/** Payload Manager's copy of each ELF against the release (H6), its version and the boot list. */
async function payloadsText() {
  const lines = [];
  const pm = await pmStatus();
  lines.push(`payload manager: ${pm.installed ? 'installed' : 'not installed'}, ${pm.running ? 'running' : 'not answering'}${pm.version ? `, ${pm.version}` : ''}`);
  for (const p of [GAME.server, GAME.backend].filter(Boolean)) {
    const s = checkSlot(p, {hash: true});
    lines.push(`${p.name}: ${s.state}: ${s.text}${s.slot ? ` (${s.slot.path}, ${s.slot.size} bytes${s.have ? `, sha256 ${s.have}` : ''})` : ''}`);
  }
  lines.push(`autoload.txt:\n${readText(AUTOLOAD, 8192) ?? '(none)'}`);
  const config = readText(`${SERVER_DIR}/config.ini`, 16 * 1024);
  if (config != null) lines.push(`${SERVER_DIR}/config.ini:\n${config}`);
  return lines.join('\n');
}

// PS5 React's Http.request takes a request body of at most 1 MiB (Ghost VR found it the hard way).
export const BODY_MAX = 1000 * 1000;
const utf8Length = text => {
  let n = 0;
  for (let i = 0; i < text.length; i++) {
    const c = text.charCodeAt(i);
    if (c < 0x80) n += 1;
    else if (c < 0x800) n += 2;
    else if (c >= 0xd800 && c < 0xdc00) { n += 4; i++; }
    else n += 3;
  }
  return n;
};

/** The report's body, its biggest logs cut (start and end kept) until it fits BODY_MAX (Ghost VR's). */
export function reportBody(head, logs) {
  let fitted = {...logs};
  let body = JSON.stringify({...head, logs: fitted});
  for (let round = 0; round < 32 && utf8Length(body) > BODY_MAX; round++) {
    const name = Object.keys(fitted).sort((a, b) => fitted[b].length - fitted[a].length)[0];
    const text = fitted[name];
    const keep = Math.floor(text.length * 0.7), start = Math.floor(keep / 4);
    fitted = {...fitted, [name]: `${text.slice(0, start)}\n[... cut to fit the report ...]\n${text.slice(text.length - (keep - start))}`};
    body = JSON.stringify({...head, logs: fitted});
  }
  return body;
}

/** Gathers the chosen items: {key: text}; an item that can't be read says why instead. */
export async function collect(items, chosen) {
  const logs = {};
  for (const item of items) {
    if (!item.fixed && !chosen.has(item.key)) continue;
    try {
      const text = await item.fetch();
      if (text != null && text !== '') logs[item.key] = String(text);
    } catch (error) {
      logs[item.key] = `(not read: ${error.message})`;
    }
  }
  return logs;
}

const WORKS_FILE = `${FileSystem.dataDir}/works.json`;

/** Tells the status page this game version got online here (once per game version and server version). */
export async function sendWorks(status) {
  const game = reportGame(status);
  if (!game.version) return;
  const key = `${GAME.report}:${game.title}:${game.version}`;
  let sent = {};
  try { sent = JSON.parse(FileSystem.readFile(WORKS_FILE)); } catch { /* none yet */ }
  if (sent[key] === status.version) return;
  try {
    const response = await Http.request(`${LOG_SITE}/works?key=${encodeURIComponent(key)}&console=${consoleId()}&server=${encodeURIComponent(status.version)}`,
      {method: 'POST', body: '', maxBytes: 4096});
    if (!response.ok) return;
    sent[key] = status.version;
    FileSystem.writeFile(WORKS_FILE, JSON.stringify(sent), {sync: true});
    note(`works: ${key} on server ${status.version}`);
  } catch { /* offline: next time */ }
}

export async function sendReport({problem, note: text, logs, server}) {
  const status = server.status || server.lastStatus;
  const game = reportGame(status);
  const head = {app: GAME.id, key: `${GAME.report}:${game.title}:${game.version || '-'}`, name: game.name, problem,
    note: text || '', console: consoleId(), appVersion: GAME.app || GAME.version, server: status?.version || '',
    firmware: status?.firmware || '', at: new Date().toISOString()};
  const body = reportBody(head, logs);
  note(`report: sending ${head.key} (${problem}), ${body.length} characters`);
  const response = await Http.request(`${LOG_SITE}/report`, {method: 'POST', body, maxBytes: 64 * 1024,
    headers: {'Content-Type': 'application/json'}});
  let reply = {};
  try { reply = await response.json(); } catch { /* not JSON */ }
  if (!response.ok) throw new Error(reply.error ? `The report wasn't taken: ${reply.error}.` : 'Couldn\'t reach theghostonline.dev. Try again later.');
  note(`report: sent as ${reply.id}`);
  const title = (logs['eboot.txt'] || '').match(/^title (\w+)$/m)?.[1];
  if (reply.eboot?.kept) {
    note(`eboot: report ${reply.id}: theghostonline.dev has this eboot.bin already`);
    tell({step: 'kept'});
  } else if (reply.eboot?.url && title) {
    sendEboot(title, reply.eboot, reply.id);   // in the background, while the player goes on
  }
  return reply.id;
}

// ---- the game's eboot.bin, when the log site asks for it

// PS5 React sends text bodies of at most 1 MiB, so a part is read from the server as base64 (720 KiB of the
// file is 983,040 characters) and passed on as it is.
const EBOOT_PART = 720 * 1024;
const EBOOT_TRIES = 6;
let upload = null;   // {step: 'sending' | 'sent' | 'kept' | 'stopped', at, bytes, error}
const listeners = new Set();
const tell = state => { upload = state; for (const fn of listeners) fn(state); };
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
const mb = n => `${(n / 1048576).toFixed(1)} MB`;

/** Calls fn with the eboot upload's state now and on each change; returns the unsubscribe. */
export function onEbootUpload(fn) {
  listeners.add(fn);
  fn(upload);
  return () => listeners.delete(fn);
}

async function sendEboot(title, ask, id) {
  if (upload?.step === 'sending') { note(`eboot: report ${id}: another one is sending`); return; }
  const bytes = ask.bytes, part = Math.min(ask.chunk || EBOOT_PART, EBOOT_PART);
  let at = ask.received || 0, tries = 0;
  tell({step: 'sending', at, bytes});
  note(`eboot: report ${id}: sending ${title}'s eboot.bin, ${mb(bytes)}, from ${mb(at)}`);
  while (at < bytes) {
    let fatal = false;
    try {
      const data = await call(SERVER, `/__eboot?title=${title}&offset=${at}&bytes=${part}`, {text: true, timeoutMs: 20000});
      const response = await request(`${ask.url}?offset=${at}`, {method: 'PUT', body: data, maxBytes: 4096,
        headers: {'X-Token': ask.token, 'Content-Type': 'text/plain'}}, 90000);
      let reply = {};
      try { reply = await response.json(); } catch { /* not JSON */ }
      // 409: the server has more or less than this part says (a lost answer): carry on from what it has.
      if (response.ok || (response.status === 409 && reply.received > 0)) {
        at = reply.received;
        tries = 0;
        tell({step: 'sending', at, bytes});
        continue;
      }
      fatal = response.status < 500;   // no such upload, a checksum that didn't match: sending again won't help
      throw new Error(reply.error || `HTTP ${response.status}`);
    } catch (error) {
      if (fatal || ++tries > EBOOT_TRIES) {
        note(`eboot: report ${id}: stopped at ${mb(at)}: ${error.message}`);
        tell({step: 'stopped', at, bytes, error: error.message});
        return;
      }
      await sleep(2000 * tries);
    }
  }
  note(`eboot: report ${id}: ${title}'s eboot.bin sent, ${mb(bytes)}`);
  tell({step: 'sent', at: bytes, bytes});
}
