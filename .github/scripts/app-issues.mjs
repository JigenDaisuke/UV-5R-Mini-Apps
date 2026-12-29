// The issues of this repository by app: gives an issue the label "app: NAME", closes the reports that an app works, and
// writes how many there are to issues.json on the branch "stats", which the Apps page of the firmware's site reads.
//   node .github/scripts/app-issues.mjs          (the workflow App issues; GH_TOKEN, GITHUB_REPOSITORY, GITHUB_EVENT_PATH)
// What people write in an issue is data here: it only picks one of the names below, and never reaches a shell.
import { readFileSync, readdirSync, existsSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

const BUILT_IN = ['WEATHER', 'HEARD', 'FM RADIO', 'SYSTEM INFO', 'TASK MANAGER'];   // in the firmware's repository, on the same page
const plain = s => s.toUpperCase().replace(/[^A-Z0-9]/g, '');

export function appNames(dir = '.') {
  const out = new Map(BUILT_IN.map(n => [plain(n), n]));
  for (const d of readdirSync(dir)) {
    const f = `${dir}/${d}/manifest.json`;
    if (!existsSync(f)) continue;
    const m = JSON.parse(readFileSync(f, 'utf8'));
    for (const n of [d, m.title || '', m.name]) if (plain(n)) out.set(plain(n), m.name);
  }
  return out;
}

const field = (body, label) => (new RegExp(`^### ${label}[ \\t]*\\r?\\n+([^\\r\\n]*)`, 'm').exec(body || '')?.[1] || '').trim();

// { app, works, radio } of an issue; app '' when it does not say. Without the form: a title that starts with an app's name
export function sort(issue, names) {
  let app = names.get(plain(field(issue.body, 'App'))) || '';
  if (!app) {
    const words = (issue.title || '').split(/[^A-Za-z0-9+]+/).filter(Boolean);
    for (let n = Math.min(4, words.length); n && !app; n--) {
      const t = plain(words.slice(0, n).join(''));
      if (t.length > 2) app = names.get(t) || '';
    }
  }
  const radio = /^NRFB?\b/.exec(field(issue.body, 'Radio'))?.[0] || '';
  return { app, works: !!field(issue.body, 'What you tried') && !field(issue.body, 'What happens'), radio };
}

const labels = i => i.labels.map(l => l.name || l);
export const appOf = i => labels(i).find(l => l.startsWith('app: '))?.slice(5) || '';

// issues (the labels decide, so a person can correct one) -> { NAME: { open, works: { NRF, NRFB } } }; one person counts once for each radio
export function count(issues) {
  const apps = {}, seen = new Set();
  for (const i of issues) {
    const app = appOf(i), l = labels(i);
    if (!app || i.pull_request) continue;
    const a = apps[app] ||= { open: 0, works: {} };
    if (!l.includes('works')) a.open += i.state === 'open';
    else {
      const r = l.includes('NRFB') ? 'NRFB' : l.includes('NRF') ? 'NRF' : '', who = `${app}/${r}/${i.user?.login}`;
      if (r && !seen.has(who)) { seen.add(who); a.works[r] = (a.works[r] || 0) + 1; }
    }
  }
  return Object.fromEntries(Object.entries(apps).sort(([a], [b]) => a < b ? -1 : 1));
}

async function main() {
  const repo = process.env.GITHUB_REPOSITORY, api = async (path, method = 'GET', body) => {
    const r = await fetch(`https://api.github.com/repos/${repo}/${path}`, { method, body: body && JSON.stringify(body),
      headers: { Authorization: 'Bearer ' + process.env.GH_TOKEN, Accept: 'application/vnd.github+json', 'User-Agent': 'app-issues' } });
    if (r.status === 404 && method === 'GET') return null;
    if (!r.ok) throw new Error(`${method} ${path}: ${r.status} ${await r.text()}`);
    return r.status === 204 ? null : r.json();
  };
  const names = appNames(), all = [];
  for (let p = 1; ; p++) {
    const some = await api(`issues?state=all&per_page=100&page=${p}`);
    all.push(...some.filter(i => !i.pull_request));
    if (some.length < 100) break;
  }
  const event = process.env.GITHUB_EVENT_PATH ? JSON.parse(readFileSync(process.env.GITHUB_EVENT_PATH, 'utf8')) : {};
  for (const i of all) {
    // an app's label taken off by hand stays off
    if (appOf(i) || (event.action === 'unlabeled' && event.issue?.number === i.number)) continue;
    const s = sort(i, names);
    if (!s.app) continue;
    const add = ['app: ' + s.app, ...(s.works ? ['works', ...(s.radio ? [s.radio] : [])] : [])];
    i.labels = await api(`issues/${i.number}/labels`, 'POST', { labels: add });
    if (s.works && i.state === 'open') { await api(`issues/${i.number}`, 'PATCH', { state: 'closed', state_reason: 'completed' }); i.state = 'closed'; }
    console.log(`#${i.number}: ${add.join(', ')}`);
  }
  // how many radios: the downloads of the release "installs" (the firmware's web/lib/installs.js)
  const files = Object.fromEntries(((await api('releases/tags/installs'))?.assets || []).map(a => [a.name.replace(/\.txt$/, ''), a.download_count]));
  const text = JSON.stringify({ installs: files, apps: count(all) }, null, 1) + '\n', content = Buffer.from(text).toString('base64');
  if (!await api('git/ref/heads/stats')) {        // a branch of its own, with nothing else in it
    const tree = await api('git/trees', 'POST', { tree: [{ path: 'issues.json', mode: '100644', type: 'blob', content: text }] });
    const c = await api('git/commits', 'POST', { message: 'issues by app', tree: tree.sha, parents: [] });
    await api('git/refs', 'POST', { ref: 'refs/heads/stats', sha: c.sha });
    return;
  }
  const old = await api('contents/issues.json?ref=stats');
  if (old && Buffer.from(old.content, 'base64').toString() === text) return;
  await api('contents/issues.json', 'PUT', { message: 'issues by app', branch: 'stats', content, ...(old ? { sha: old.sha } : {}) });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) await main();
