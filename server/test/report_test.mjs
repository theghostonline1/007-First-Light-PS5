// What the console app's own report.js collects from a running server (diag_test.py starts it):
//   node report_test.mjs <port>   prints {items: {key: label}, logs: {key: text}}
// PS5 React and React are stand-ins: files are read under $DIAG_ROOT, and HTTP goes to the server's port.
import {registerHooks} from 'node:module';

const port = process.argv[2];
const STUBS = {
  '@ps5-react/core': `
    import {readFileSync} from 'node:fs';
    const none = () => { throw new Error('no such file'); };
    export const FileSystem = {dataDir: '/nonexistent', readFile: path => readFileSync(process.env.DIAG_ROOT + path, 'utf8'), writeFile: none, stat: none, readDir: none, readdir: none, exists: () => false};
    export const Downloads = {};
    export const Http = {request: (url, {method, body} = {}) => fetch(url.replace(/^http:\\/\\/127\\.0\\.0\\.1:8007/, 'http://127.0.0.1:${port}'), {method, body: body || undefined})};`,
  react: 'export const useCallback = 0, useEffect = 0, useRef = 0, useState = 0;',
};
registerHooks({
  resolve: (name, context, next) => (STUBS[name] ? {url: `stub:${name}`, shortCircuit: true} : next(name, context)),
  load: (url, context, next) => (url.startsWith('stub:') ? {format: 'module', source: STUBS[url.slice(5)], shortCircuit: true}
    : next(url, url.includes('/app/') ? {...context, format: 'module'} : context)),
});

const {collect, reportItems} = await import('../../app/bond-server/src/data/report.js');
const status = await (await fetch(`http://127.0.0.1:${port}/__status`)).json();
const wanted = new Set(['status.json', 'server.log', 'crash.txt', 'game-files.txt']);
const items = reportItems({status});
const logs = await collect(items.filter(i => wanted.has(i.key)), wanted);
console.log(JSON.stringify({items: Object.fromEntries(items.map(i => [i.key, i.label])), logs}));
process.exit(0);
