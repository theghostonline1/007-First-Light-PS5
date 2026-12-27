// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The server's release files: their sizes and SHA-256 (built in when this app was made, and the newest
// release's SHA256SUMS when the console is online), whether the ELF Payload Manager holds is one of
// them (a cut-off download never starts: H6), and a verified download into its slot.
import {Downloads, FileSystem} from '@ps5-react/core';
import {GAME} from '../../game.js';
import {SUMS} from '../../sums.js';
import {request} from './net.js';
import {note} from './notes.js';
import {placeInSlot, slotOf} from './pm.js';

const API = `https://api.github.com/repos/theghostonline1/${GAME.repo}`;
export const RELEASES = `https://github.com/theghostonline1/${GAME.repo}/releases`;
/** This app's own version: later than the server's when only the app changed. */
export const APP = GAME.app || GAME.version;

let latest = null;  // {tag, version, sums: {name: {size, sha256}}, urls: {name: url}, at}

const parseSums = text => Object.fromEntries((text || '').split('\n').map(l => /^([0-9a-f]{64})\s+\*?(\S+)$/.exec(l.trim()))
  .filter(Boolean).map(m => [m[2], {sha256: m[1]}]));

// GitHub's API answers 60 calls an hour for one address, which a shared line can use up (403 or 429). Its feed
// page has no such limit and names the newest release; the files' addresses follow from the tag, their SHA-256
// from its SHA256SUMS.
async function releaseData() {
  const response = await request(`${API}/releases/latest`, {maxBytes: 1024 * 1024, headers: {Accept: 'application/json', 'User-Agent': GAME.server.name}}, 12000);
  if (response.ok) return response.json();
  if (response.status !== 403 && response.status !== 429) throw new Error(`GitHub answered ${response.status}`);
  const feed = await request(`${RELEASES}.atom`, {maxBytes: 1024 * 1024, headers: {'User-Agent': GAME.server.name}}, 12000);
  if (!feed.ok) throw new Error(`GitHub answered ${response.status}`);
  const tag = [...(await feed.text()).matchAll(/\/releases\/tag\/(v\d[\w.-]*)"/g)].map(m => m[1])
    .reduce((best, t) => (!best || compareVersions(t.slice(1), best.slice(1)) > 0 ? t : best), '');
  if (!tag) throw new Error('GitHub lists no release');
  return {tag_name: tag, assets: [{name: 'SHA256SUMS', browser_download_url: `${RELEASES}/download/${tag}/SHA256SUMS`}]};
}

/** The newest release (cached 10 minutes): tag, version and its files' sizes and SHA-256. */
export async function latestRelease(force = false) {
  if (latest && !force && Date.now() - latest.at < 600000) return latest;
  const data = await releaseData();
  const assets = data.assets || [];
  const sumsAsset = assets.find(a => a.name === 'SHA256SUMS');
  let sums = {};
  if (sumsAsset) {
    const r = await request(sumsAsset.browser_download_url, {maxBytes: 64 * 1024}, 12000);
    if (r.ok) sums = parseSums(await r.text());
  }
  const urls = {};
  for (const a of assets) {
    urls[a.name] = a.browser_download_url;
    if (a.size != null) sums[a.name] = {...(sums[a.name] || {}), size: a.size};
  }
  latest = {tag: data.tag_name, version: String(data.tag_name || '').replace(/^v/, ''), sums, urls, at: Date.now()};
  return latest;
}

export const knownSum = name => SUMS[name] || latest?.sums?.[name] || null;

const hashCache = new Map();  // path -> {size, mtime, sha256}

/** SHA-256 of a file, cached while its size and time stay the same (the console hashes ~100 MB/s). */
export function hashOf(path) {
  const st = FileSystem.stat(path);
  if (!st) return null;
  const hit = hashCache.get(path);
  if (hit && hit.size === st.size && hit.mtime === st.mtime) return hit.sha256;
  const sha256 = FileSystem.sha256(path);
  hashCache.set(path, {size: st.size, mtime: st.mtime, sha256});
  return sha256;
}

/**
 * What Payload Manager holds for a payload ({name, slot}): {state, slot, expected, have, text}.
 * state: missing | ok | short | damaged | unknown (a build this app doesn't know).
 */
export function checkSlot(payload, {hash = false} = {}) {
  const slot = slotOf(payload.slot);
  if (!slot) return {state: 'missing', text: `${payload.name} isn't in Payload Manager`};
  const expected = knownSum(slot.file);
  if (!expected) return {state: 'unknown', slot, text: `${slot.file}, ${slot.size.toLocaleString?.() || slot.size} bytes`};
  if (expected.size != null && slot.size !== expected.size) {
    const short = expected.size - slot.size;
    return {state: short > 0 ? 'short' : 'damaged', slot, expected,
      text: short > 0 ? `${slot.file} is ${short.toLocaleString?.() || short} bytes short: the download was cut off`
        : `${slot.file} is ${-short} bytes too long`};
  }
  if (hash && expected.sha256) {
    let sha = '';
    try { sha = hashOf(slot.path); } catch (error) { return {state: 'unknown', slot, text: `can't read it: ${error.message}`}; }
    if (sha !== expected.sha256) return {state: 'damaged', slot, expected, have: sha, text: `${slot.file} doesn't match the release`};
    return {state: 'ok', slot, expected, have: sha, text: `${slot.file}, matches the release`};
  }
  return {state: 'ok', slot, expected, text: `${slot.file}, the release's size`};
}

/** Downloads a payload's release ELF (this app's version unless given), checked against SHA256SUMS. */
export async function downloadPayload(payload, onProgress, version = GAME.version) {
  const name = `${payload.name}-${version}.elf`;
  let url = `${RELEASES}/download/v${version}/${name}`;
  let expected = SUMS[name];
  try {
    const rel = await latestRelease();
    if (rel.version === version) { url = rel.urls[name] || url; expected = {...rel.sums[name], ...expected}; }
  } catch (error) { note(`release: ${error.message}`); }
  const dir = '/data/pldmgr/payloads/local';
  FileSystem.mkdir(`${dir}/${payload.slot}`, {recursive: true});
  const destination = `${dir}/${payload.slot}/${name}.part`;
  if (FileSystem.exists(destination)) FileSystem.remove(destination);
  note(`release: downloading ${url}`);
  const task = Downloads.enqueue({url, destination, sha256: expected?.sha256, expectedBytes: expected?.size, rejectHtml: true});
  const off = task.subscribe(s => onProgress?.({received: s.received || 0, total: expected?.size || s.total || 0}));
  try { await task.done; } finally { off(); }
  if (expected?.sha256 && FileSystem.sha256(destination) !== expected.sha256) {
    FileSystem.remove(destination);
    throw new Error(`${name} didn't match its SHA-256 after downloading`);
  }
  const target = placeInSlot(payload.slot, destination, name, url);
  note(`release: ${name} in ${target}`);
  return target;
}

/** -1, 0 or 1: a against b as dotted versions. */
export function compareVersions(a, b) {
  const pa = String(a).split('.').map(Number), pb = String(b).split('.').map(Number);
  for (let i = 0; i < Math.max(pa.length, pb.length); i++) {
    const d = (pa[i] || 0) - (pb[i] || 0);
    if (d) return d > 0 ? 1 : -1;
  }
  return 0;
}
