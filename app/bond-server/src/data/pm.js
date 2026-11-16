// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// Payload Manager (itsPLK's pldmgr, 0.6), from Ghost Launcher: where the server's ELF lives and how it
// starts. A slot is /data/pldmgr/payloads/local/<slot>/ with the ELF under its release name (version
// included, like hitman-server-0.5.0.elf) and meta.json naming it. It starts one on request (POST
// :8084/loadpayload:<path>, X-PLDMGR-Request: 1) and at boot from /data/pldmgr/autoload.txt (lines like
// local/<slot>, with !<ms> waits). Nothing is ever sent to the ELF loader on :9021 directly.
import {FileSystem} from '@ps5-react/core';
import {request} from './net.js';
import {note} from './notes.js';

export const PM = 'http://127.0.0.1:8084';
export const LOCAL = '/data/pldmgr/payloads/local';
export const AUTOLOAD = '/data/pldmgr/autoload.txt';
const WAIT = '!3000';

const lines = text => (text || '').split('\n').map(line => line.trim()).filter(Boolean);

/** Whether Payload Manager is on this console (its folder) and answering (its API), and its version. */
export async function pmStatus() {
  const installed = FileSystem.exists('/data/pldmgr');
  try {
    const response = await request(`${PM}/list_payloads`, {maxBytes: 1024 * 1024}, 3000);
    let version = '';
    try { version = (await (await request(`${PM}/version`, {maxBytes: 4096}, 2000)).text()).trim().slice(0, 40); } catch { /* old */ }
    return {installed, running: response.ok, version};
  } catch {
    return {installed, running: false, version: ''};
  }
}

/** What the slot holds: {file, path, dir, size, mtime} or null. Older layouts kept payloads/<slot>/. */
export function slotOf(slot) {
  for (const dir of [`${LOCAL}/${slot}`, `/data/pldmgr/payloads/${slot}`]) {
    if (!FileSystem.exists(dir)) continue;
    let file = null;
    try { file = JSON.parse(FileSystem.readFile(`${dir}/meta.json`)).filename || null; } catch { /* no meta */ }
    if (!file || !FileSystem.exists(`${dir}/${file}`)) {
      const elfs = FileSystem.readDir(dir).filter(e => e.name.endsWith('.elf')).map(e => e.name).sort();
      file = elfs[elfs.length - 1] || null;
    }
    if (!file) continue;
    const st = FileSystem.stat(`${dir}/${file}`);
    return {file, path: `${dir}/${file}`, dir, size: st?.size ?? -1, mtime: st?.mtime ?? 0};
  }
  return null;
}

/** Puts a downloaded ELF in its slot under its release name and removes the old one. */
export function placeInSlot(slot, downloaded, name, origin) {
  const dir = `${LOCAL}/${slot}`;
  FileSystem.mkdir(dir, {recursive: true});
  const before = slotOf(slot);
  const target = `${dir}/${name}`;
  if (FileSystem.exists(target)) FileSystem.remove(target);
  FileSystem.rename(downloaded, target);
  FileSystem.chmod(target, 0o777);
  const meta = {schema: 2, kind: 'local', filename: name, installed_at: new Date().toISOString(), origin: 'server_app', origin_detail: origin};
  FileSystem.writeFile(`${dir}/meta.json.tmp`, `${JSON.stringify(meta, null, 2)}\n`, {sync: true});
  FileSystem.rename(`${dir}/meta.json.tmp`, `${dir}/meta.json`);
  if (before && before.file !== name && before.dir === dir) {
    try { FileSystem.remove(before.path); } catch (error) { note(`pm: old ${before.file} stays (${error.message})`); }
  }
  FileSystem.chmod(dir, 0o777);
  return target;
}

/** The running processes' names (Payload Manager's list), lower case; [] when it doesn't answer. */
export async function runningNames() {
  try {
    const response = await request(`${PM}/processes_list`, {maxBytes: 1024 * 1024}, 3000);
    if (!response.ok) return [];
    const data = await response.json();
    const items = Array.isArray(data) ? data : data.processes || [];
    return items.map(p => String(p.name || p.comm || '').toLowerCase()).filter(Boolean);
  } catch {
    return [];
  }
}

/** Starts a payload now. True when Payload Manager took it. */
export async function startPayload(path) {
  const url = `${PM}/loadpayload:${path}`;
  try {
    let response = await request(url, {method: 'POST', headers: {'X-PLDMGR-Request': '1'}, body: '', maxBytes: 65536}, 15000);
    if (response.status === 404 || response.status === 405) response = await request(url, {method: 'GET', maxBytes: 65536}, 15000);
    const text = response.ok ? (await response.text()).trim() : '';
    note(`pm: start ${path}: ${response.status} ${text.slice(0, 80)}`);
    return response.ok && text !== 'Invalid payload name';
  } catch (error) {
    note(`pm: start ${path}: ${error.message}`);
    return false;
  }
}

export function autoloads(slot) {
  try { return lines(FileSystem.readFile(AUTOLOAD)).includes(`local/${slot}`); } catch { return false; }
}

/** Adds or removes local/<slot> at the end of the boot list (with a short wait before it). */
export function setAutoload(slot, on) {
  if (!FileSystem.exists(AUTOLOAD)) return false;
  const entry = `local/${slot}`;
  const all = lines(FileSystem.readFile(AUTOLOAD));
  if (all.includes(entry) === on) return true;
  const kept = all.filter((line, i) => line !== entry && !(line === WAIT && all[i + 1] === entry));
  const next = on ? [...kept, WAIT, entry] : kept;
  FileSystem.writeFile(`${AUTOLOAD}.tmp`, `${next.join('\n')}\n`, {sync: true});
  FileSystem.rename(`${AUTOLOAD}.tmp`, AUTOLOAD);
  note(`pm: ${entry} ${on ? 'starts with the console' : 'no longer starts with the console'}`);
  return true;
}
