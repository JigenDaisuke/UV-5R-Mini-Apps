// node .github/scripts/app-issues.test.mjs   (from the repository's root)
import { appNames, sort, count, missing, day } from './app-issues.mjs';
let bad = 0;
const is = (got, want, what) => { const ok = JSON.stringify(got) === JSON.stringify(want); bad += !ok; console.log(ok ? 'ok   ' : 'FAIL ', what, ok ? '' : JSON.stringify(got)); };
const names = appNames();
const form = (app, radio, last, extra = '') => `### App\n\n${app}\n\n### App version\n\n_No response_\n\n### Radio\n\n${radio}\n\n### Firmware version\n\n1.0.28\n\n### ${last}\n\ntext${extra}`;
is(sort({ title: 'x', body: form('dmr', 'NRFB (stock V0.04, V0.05)', 'What happens') }, names), { app: 'DMR', works: false, radio: 'NRFB' }, 'a problem by the form');
is(sort({ title: 'x', body: form('D-Star', 'NRF (stock V0.26, V0.27)', 'What you tried') }, names), { app: 'D-STAR', works: true, radio: 'NRF' }, 'a report that it works');
is(sort({ title: 'x', body: form('DMR', 'NRF (stock V0.26, V0.27)', 'What happens', '\n### What you tried\n\nno') }, names).works, false, 'a problem stays one whatever is in its text');
for (const [t, n] of [['Lockee - FM Broadcast', 'LOCKEE'], ['CWBEACON saving TEXT', 'CW BEACON'], ['Simplehome Tweaks', 'SIMPLE HOME'], ['Issue with bluetooth connection', ''], ['P25-P2: no voice', 'P25-P2'], ['P25: no voice', 'P25'], ['fm radio pops', 'FM RADIO']])
  console.log('     ', t, '->', sort({ title: t, body: '' }, names).app, n ? '' : '(none)');
is(sort({ title: 'Issue with bluetooth', body: null }, names).app, '', 'no app named: none');
is(sort({ title: 'x', body: form('$(rm -rf /)', 'NRF', 'What happens') }, names).app, '', 'a name that is none of ours: none');
const i = (n, state, user, ...l) => ({ number: n, state, user: { login: user }, labels: l.map(name => ({ name })) });
is(count([i(1, 'open', 'a', 'app: DMR'), i(2, 'closed', 'a', 'app: DMR', 'bug'), i(3, 'open', 'b', 'app: DMR'), i(4, 'closed', 'a', 'app: DMR', 'works', 'NRF'), i(5, 'closed', 'a', 'app: DMR', 'works', 'NRF'),
  i(6, 'closed', 'a', 'app: DMR', 'works', 'NRFB'), i(7, 'closed', 'b', 'app: CALC', 'works', 'NRF'), i(8, 'open', 'c')]),
  { CALC: { open: 0, works: { NRF: 1 } }, DMR: { open: 2, works: { NRF: 1, NRFB: 1 } } }, 'the counts: open problems; people it works for, once for each radio');
is(missing(new Map([['a', 'CW BEACON'], ['b', 'CW BEACON'], ['c', '2.4G FINDER']]), [{ name: 'app-cw-beacon.txt' }]), ['use-web.txt', 'use-android.txt', 'use-windows.txt', 'use-mac.txt', 'use-linux.txt', ...['facebook', 'instagram', 'reddit', 'youtube', 'github', 'google', 'bing', 'duckduckgo', 'chatgpt', 'claude', 'gemini', 'copilot', 'perplexity', 'twitter', 'discord', 'direct', 'other'].map(s => `from-${s}.txt`), 'vote-up-cw-beacon.txt', 'vote-down-cw-beacon.txt', 'app-2-4g-finder.txt', 'vote-up-2-4g-finder.txt', 'vote-down-2-4g-finder.txt'], 'a tally file for each app that has none');
is(day([{ name: 'new-nrf-v0.27.txt', download_count: 3 }, { name: 'again.txt', download_count: 9 }, { name: 'update-nrf.txt', download_count: 2 }, { name: 'app-dmr.txt', download_count: 4 }]), { flashed: 3, updated: 2, apps: 4, files: { 'new-nrf-v0.27': 3, again: 9, 'update-nrf': 2, 'app-dmr': 4 } }, 'the totals of a day');
console.log(bad ? bad + ' FAILED' : 'app-issues: all passed');
process.exit(bad ? 1 : 0);
