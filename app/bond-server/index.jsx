// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 theghostonline
// The console app of a game's local server (HITMAN, 007 First Light, Gran Turismo 7): the splash, then
// the GPU stage in the game's colours behind the top bar's tabs: Server, Activity, Report and Settings.
// A Media tab app, so it opens over the game without closing it. The game going online brightens the
// stage and lights the controller in the game's colour.
import {useCallback, useEffect, useRef, useState} from 'react';
import {AppRegistry, View, FocusScope, Sound, motion, AnimatePresence} from '@ps5-react/core';
import {Splash} from './splash.jsx';
import {Hints} from './ui.jsx';
import {useInterfaceSounds, notify as notifySound} from './sounds.js';
import {TopBar, TABS} from './src/ui/topbar.jsx';
import {FocusBridge, focusKey, focusedKey} from './src/ui/focus.jsx';
import {Backdrop, HaloFollower, burstHere, hasStage, light} from './src/ui/stage.jsx';
import {Toast, useToast} from './src/ui/kit.jsx';
import {Keyboard} from './src/ui/keyboard.jsx';
import {ServerScreen, launchTitle} from './src/screens/server.jsx';
import {ActivityScreen} from './src/screens/activity.jsx';
import {ReportScreen} from './src/screens/report.jsx';
import {SettingsScreen} from './src/screens/settings.jsx';
import {useServer} from './src/data/server.js';
import {loadPrefs, savePrefs} from './src/data/prefs.js';
import {note} from './src/data/notes.js';
import {sendWorks} from './src/data/report.js';
import {GAME} from './game.js';
import {ACCENT} from './src/theme.js';

const SCREENS = {server: ServerScreen, activity: ActivityScreen, report: ReportScreen, settings: SettingsScreen};
const KEYS = TABS.map(t => t.key);

// Full-screen containers only translate; their small children fade through the propagated labels.
const page = {
  hidden: {x: 36},
  shown: {x: 0, transition: {type: 'tween', duration: 0.22, ease: 'easeOut', staggerChildren: 0.045}},
  gone: {x: -24, transition: {type: 'tween', duration: 0.12, ease: 'easeIn'}},
};

function hints(inTabs, tab, server) {
  if (inTabs) return [['shoulders', 'Switch'], ['cross', 'Open']];
  if (tab === 'server') return [['cross', server.up ? 'Select' : 'Start'], ['circle', 'Back'], ['shoulders', 'Switch']];
  if (tab === 'activity') return [['cross', 'Filter'], ['circle', 'Back'], ['shoulders', 'Switch']];
  return [['cross', 'Select'], ['circle', 'Back'], ['shoulders', 'Switch']];
}

function Main({server, prefs, onPrefs}) {
  const [tab, setTab] = useState('server');
  const [, setFocusTick] = useState(0);  // re-render on moves: the hints follow focus
  const [toast, show] = useToast();
  const [ask, setAsk] = useState(null);  // the keyboard's request while it is open
  const Screen = SCREENS[tab];
  const key = focusedKey();
  const inTabs = !key || key.startsWith('tab:');
  useInterfaceSounds(() => setFocusTick(t => t + 1));

  useEffect(() => { if (server.event) show(server.event.text, {ms: 4200}); }, [server.event]); // eslint-disable-line react-hooks/exhaustive-deps
  const online = server.phase === 'online';
  useEffect(() => { light(tab === 'server' ? 'main' : 'calm', online); }, [tab, online]);
  const wasOnline = useRef(false);
  useEffect(() => {
    if (online && !wasOnline.current) {
      burstHere(ACCENT);
      try { Sound.play(notifySound); } catch { /* a nicety */ }
      if (server.status) sendWorks(server.status);
    }
    wasOnline.current = online;
  }, [online]);

  // Start the game too: once a start from this app reaches "waiting", the game opens (never earlier,
  // so the patcher sees it from its first instruction, H8).
  const wantGame = useRef(false);
  useEffect(() => {
    if (!wantGame.current || server.phase !== 'waiting') return;
    wantGame.current = false;
    const title = launchTitle(server.status);
    if (title) { note(`starting ${title} for the player`); server.startGame(title, 1500); show('Starting the game'); }
  }, [server.phase]); // eslint-disable-line react-hooks/exhaustive-deps
  // At open the cursor is on the Server tab, so the first Cross only moved into the page and the
  // second started the server. Once the first look at the server shows it isn't running, move the
  // cursor to the Start tile, so one press starts it. Only once, only while the cursor is still on
  // the tabs and the Server tab is open, and never while the server runs: then that tile is Stop.
  const placed = useRef(false);
  useEffect(() => {
    if (placed.current || !server.history.length) return;  // history grows by one per look
    placed.current = true;
    if (tab !== 'server' || !inTabs || server.up || server.starting || server.busy) return;
    const place = tries => {
      const now = focusedKey();
      if (now && !now.startsWith('tab:')) return;  // the player has moved on
      if (!focusKey('action') && tries > 0) setTimeout(() => place(tries - 1), 50);  // tile not there yet
    };
    place(10);
  }, [server.history.length]); // eslint-disable-line react-hooks/exhaustive-deps

  const startGame = useCallback(() => {
    const title = launchTitle(server.status);
    if (title) { server.startGame(title, 0); show('Starting the game'); }
  }, [server, show]);
  const serverWithStart = {...server, start: async () => { wantGame.current = prefs.startGame; await server.start(); }};

  // L1/R1 switch tabs from anywhere by focusing the tab, which opens it.
  const onAction = action => {
    if (action !== 'l1' && action !== 'r1') return false;
    const to = (KEYS.indexOf(tab) + (action === 'r1' ? 1 : KEYS.length - 1)) % KEYS.length;
    return focusKey(`tab:${KEYS[to]}`);
  };
  const go = useCallback(name => { setTab(name); setTimeout(() => focusKey(`tab:${name}`), 20); }, []);
  const askText = useCallback(options => new Promise(resolve => {
    setAsk({...options, resolve});
  }), []);
  const closeKeyboard = (text, back) => {
    const pending = ask;
    setAsk(null);
    pending?.resolve(text);
    setTimeout(() => focusKey(back || 'report:note'), 30);
  };
  const enter = () => focusKey(tab === 'server' ? 'action' : tab === 'report' ? `problem:${GAME.problems[0].key}`
    : tab === 'activity' ? 'activity:requests' : 'setting:boot:true');

  return (
    <FocusScope onAction={onAction}>
      <View className="w-screen h-screen">
        <TopBar tab={tab} inTabs={inTabs} onSelect={setTab} onEnter={enter} phase={server.phase} />
        <FocusScope focusKey="content" onBack={() => focusKey(`tab:${tab}`)}>
          <View className="absolute left-[64px] right-[64px] top-[112px] bottom-[64px]">
            <AnimatePresence mode="wait">
              <motion.View key={tab} className="absolute inset-0" variants={page} initial="hidden" animate="shown" exit="gone">
                <Screen server={serverWithStart} prefs={prefs} onPrefs={onPrefs} onGo={go} onStartGame={startGame}
                  onAskText={askText} show={show} />
              </motion.View>
            </AnimatePresence>
          </View>
        </FocusScope>
        <View className="absolute right-[64px] bottom-[22px]">
          <Hints items={hints(inTabs, tab, server)} />
        </View>
        <Toast toast={toast} />
        {ask ? <Keyboard title={ask.title} value={ask.value} placeholder={ask.placeholder}
          onDone={text => closeKeyboard(text)} onCancel={() => closeKeyboard(null)} /> : null}
      </View>
    </FocusScope>
  );
}

function App() {
  const [phase, setPhase] = useState('splash');
  const [prefs, setPrefs] = useState(loadPrefs);
  const server = useServer();
  const done = useCallback(() => setPhase('main'), []);
  useEffect(() => { light('main', false); note(`${GAME.name} app ${GAME.app || GAME.version} opened`); }, []);
  const onPrefs = next => { setPrefs(next); savePrefs(next); };

  return (
    <View className={hasStage() ? 'w-screen h-screen' : 'w-screen h-screen bg-ink'}>
      <Backdrop />
      <FocusBridge />
      <HaloFollower />
      <AnimatePresence mode="wait">
        {phase === 'splash'
          ? <Splash key="splash" onDone={done} />
          : <Main key="main" server={server} prefs={prefs} onPrefs={onPrefs} />}
      </AnimatePresence>
    </View>
  );
}

AppRegistry.registerComponent(GAME.server.name, () => App);
