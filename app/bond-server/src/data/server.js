// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The server as the screens see it. Polls the payload's console-only /__status (diag.c) on
// 127.0.0.1:<port> and exposes:
//   {phase: 'stopped' | 'starting' | 'waiting' | 'patching' | 'online' | 'unsupported' | 'failed',
//    up, status (the JSON), backend: {up, version, pid} | null, slot: checkSlot(), game: the running or
//    last game with its version check, warnings, event, start(), stop(), startGame(title), refresh()}
// On the Mac preview the server's host build answers on the same port (tools/sim.py).
import {useCallback, useEffect, useRef, useState} from 'react';
import {GAME} from '../../game.js';
import {request} from './net.js';
import {note} from './notes.js';
import {startPayload, slotOf} from './pm.js';
import {checkSlot, downloadPayload} from './release.js';

export const SERVER = `http://127.0.0.1:${GAME.server.port}`;
export const BACKEND = GAME.backend ? `http://127.0.0.1:${GAME.backend.port}` : null;
const POLL_MS = 1000;
const START_WAIT_MS = 25000;   // Payload Manager, the loader and the server's own start
const HISTORY = 90;            // request counts kept for the Activity sparkline

export async function call(base, path, {method = 'GET', timeoutMs = 4000, maxBytes = 4 * 1024 * 1024, text = false} = {}) {
  const response = await request(base + path, {method, maxBytes, body: method === 'POST' ? '' : undefined}, timeoutMs);
  const body = await response.text();
  if (text) {
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    return body;
  }
  const data = body ? JSON.parse(body) : {};
  if (!response.ok) { const e = new Error(data.description || data.error || `HTTP ${response.status}`); e.status = response.status; throw e; }
  return data;
}

/** The text after the game was last seen, newest first, from the patcher's timeline. */
function patcherSince(status) {
  const timeline = status?.timeline || [];
  let from = 0;
  for (let i = timeline.length - 1; i >= 0; i--) {
    if (/^game \S+ running as pid/.test(timeline[i].text)) { from = i; break; }
  }
  return timeline.slice(from).map(t => t.text).reverse();
}

/** The game's version against the builds this server knows, or has worked out itself ("<version>, found ..." in its status). */
export function versionCheck(info, status) {
  const v = info?.contentVersion || '';
  if (!v) return {known: false, supported: null, text: 'Version not read yet'};
  if (GAME.builds.includes(v)) return {known: true, supported: true, text: v};
  const note = GAME.buildNote?.[v];
  if (note && /carries/.test(note)) return {known: true, supported: true, text: `${v}, ${note}`};
  if (!note && String(status?.state?.gameBuild || '').startsWith(`${v}, found`)) return {known: true, supported: true, text: `${v}, set up by the server`};
  return {known: true, supported: false, text: note ? `${v}: ${note}` : `${v} isn't supported yet`};
}

/** A modified dump: a supported version whose eboot isn't the retail one this app knows. */
export function ebootCheck(info) {
  const sha = info?.eboot?.sha256;
  const known = GAME.knownEboots || {};
  if (!sha || !Object.keys(known).length) return null;
  if (known[sha]) return {retail: true, text: known[sha]};
  const v = info?.contentVersion;
  if (Object.values(known).some(name => name.startsWith(v))) return {retail: false, text: 'Not the retail eboot (modified dump?)'};
  return null;
}

export function phaseOf(up, starting, status) {
  if (!up) return starting ? 'starting' : 'stopped';
  const game = status?.game;
  if (!game?.running) return 'waiting';
  const said = patcherSince(status);
  for (const text of said) {
    if (/unknown game build|not a supported build|unsupported/i.test(text)) return 'unsupported';
    if (/not patched/i.test(text)) return 'failed';
    if (/patched|back in front|suspended behind an app/i.test(text)) {
      // Patched is not online yet: where the game reports its own state, Online waits for it (007 on
      // the console 11-16 showed Online at its title screen, state 1 OFFLINE).
      const value = GAME.state && status.state?.[GAME.state.key];
      return value && !GAME.state.online.test(String(value)) ? 'patching' : 'online';
    }
  }
  return 'patching';
}

export function useServer() {
  const [state, setState] = useState({up: false, status: null, lastStatus: null, backend: null, history: []});
  const [starting, setStarting] = useState(false);
  const [slot, setSlot] = useState(() => checkSlot(GAME.server));
  const [event, setEvent] = useState(null);
  const [busy, setBusy] = useState(null);   // {what, received, total} while downloading
  const startedAt = useRef(0);
  const startingRef = useRef(false);
  const backendSeen = useRef(false);
  const say = useCallback(text => setEvent({id: Date.now(), text}), []);

  const refreshSlot = useCallback((hash = false) => {
    const s = checkSlot(GAME.server, {hash});
    setSlot(s);
    return s;
  }, []);

  useEffect(() => {
    let alive = true, timer = null, tick = 0;
    const poll = async () => {
      if (!alive) return;
      let status = null;
      try { status = await call(SERVER, '/__status', {timeoutMs: 3000}); } catch { status = null; }
      let backend = null;
      if (BACKEND && (tick++ % 3 === 0 || !backendSeen.current)) {
        try { backend = {up: true, ...(await call(BACKEND, GAME.backend.ping, {timeoutMs: 2500}))}; } catch { backend = {up: false}; }
        backendSeen.current = backend.up;
      }
      if (!alive) return;
      if (status && startingRef.current) {
        startingRef.current = false;
        setStarting(false);
        note(`server ${status.version} answering`);
      } else if (!status && startingRef.current && Date.now() - startedAt.current > START_WAIT_MS) {
        startingRef.current = false;
        setStarting(false);
        const s = refreshSlot(true);
        say(s.state === 'ok' ? 'The server didn\'t start. Send a report so the loader\'s lines come with it.' : s.text);
        note(`server did not answer within ${START_WAIT_MS / 1000} s; slot: ${s.text}`);
      }
      setState(prev => {
        const newest = status?.requests?.length ? status.requests[status.requests.length - 1].at : '';
        const fresh = status && prev.lastAt ? (status.requests || []).filter(r => r.at > prev.lastAt).length : 0;
        // The last answer stays for a report after the server went away.
        return {up: !!status, status, lastStatus: status || prev.lastStatus, backend: backend || prev.backend,
          lastAt: newest || prev.lastAt, history: [...prev.history.slice(-(HISTORY - 1)), fresh]};
      });
      timer = setTimeout(poll, startingRef.current ? 500 : POLL_MS);
    };
    poll();
    return () => { alive = false; clearTimeout(timer); };
  }, []); // eslint-disable-line react-hooks/exhaustive-deps

  /** Loads the server through Payload Manager, downloading the release ELF first when it's missing or damaged. */
  const start = useCallback(async () => {
    if (startingRef.current) return;
    let s = refreshSlot(false);
    if (s.state === 'missing' || s.state === 'short' || s.state === 'damaged') {
      try {
        setBusy({what: GAME.server.name, received: 0, total: 0});
        say(s.state === 'missing' ? `Downloading ${GAME.server.name}` : `${s.text}. Downloading it again`);
        await downloadPayload(GAME.server, p => setBusy({what: GAME.server.name, ...p}));
        if (GAME.backend) {
          const b = checkSlot(GAME.backend);
          if (b.state !== 'ok' && b.state !== 'unknown') await downloadPayload(GAME.backend, p => setBusy({what: GAME.backend.name, ...p}));
        }
      } catch (error) {
        note(`download failed: ${error.message}`);
        const code = /HTTP (\d{3})/.exec(error.message)?.[1];
        say(code ? `Download failed: GitHub answered ${code}` : /resolve|connect|network/i.test(error.message)
          ? 'Download failed: the console isn\'t online' : `Download failed: ${error.message.slice(0, 80)}`);
        return;
      } finally {
        setBusy(null);
      }
      s = refreshSlot(false);
    }
    const target = slotOf(GAME.server.slot);
    if (!target) { say('Payload Manager has no copy of the server'); return; }
    startedAt.current = Date.now();
    startingRef.current = true;
    setStarting(true);
    const ok = await startPayload(target.path);
    note(`start ${target.path}: ${ok ? 'taken' : 'refused'}`);
    if (!ok) {
      startingRef.current = false;
      setStarting(false);
      say('Payload Manager didn\'t take it. Is Payload Manager running?');
    }
  }, [refreshSlot, say]);

  const stop = useCallback(async () => {
    try { await call(SERVER, '/admin/shutdown', {method: 'POST', timeoutMs: 3000}); } catch { /* already gone */ }
    if (BACKEND) { try { await call(BACKEND, '/__qjs/shutdown', {method: 'POST', timeoutMs: 3000}); } catch { /* gone */ } }
    note('server stopped from the app');
  }, []);

  const startGame = useCallback(async (title, wait = 0) => {
    try {
      await call(SERVER, `/__launch?title=${title}&wait=${wait}`, {method: 'POST', timeoutMs: 4000});
      note(`start game ${title} asked`);
      return true;
    } catch (error) {
      say(`Couldn't start the game: ${error.message}`);
      return false;
    }
  }, [say]);

  const phase = phaseOf(state.up, starting, state.status);
  return {...state, phase, starting, slot, refreshSlot, event, busy, say, start, stop, startGame};
}
