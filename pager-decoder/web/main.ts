// PAGER's page: every message the radio has heard, newest first, with the time of this browser. The radio says how long ago
// each one came in; its own clock is not used. The list is kept in the browser (radio.save) and goes on where it was.
declare const radio: {
  send(text: string): Promise<string[]>;
  onMessage(fn: (text: string) => void): void;
  save?(text: string): void;
  load?(): Promise<string>;
};
type Msg = { g: number; n: number; at: number; proto: number; rate: number; func: number; kind: number; cap: string; text: string };

const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;
const KEEP = 1000, STEP = 100;               // messages kept, and drawn at a time
const find = $<HTMLInputElement>('find'), kind = $<HTMLSelectElement>('kind'), list = $('list'), forget = $<HTMLButtonElement>('forget');
let all: Msg[] = [];                         // oldest first
let gen = 0, had = 0, only = '', shown = STEP, waiting = 0, asking = false, again = false, running = false, saveAt = 0;

const el = (tag: string, text = '', cls = '') => { const e = document.createElement(tag); e.textContent = text; if (cls) e.className = cls; return e; };
const clock = new Intl.DateTimeFormat(undefined, { hour: '2-digit', minute: '2-digit', second: '2-digit', hourCycle: 'h23' });
const dayOf = (t: number) => new Date(t).toDateString();
function dayName(t: number) {
  const back = new Date(); back.setDate(back.getDate() - 1);
  if (dayOf(t) === dayOf(Date.now())) return 'Today';
  if (dayOf(t) === back.toDateString()) return 'Yesterday';
  return new Date(t).toLocaleDateString(undefined, { weekday: 'long', day: 'numeric', month: 'long' });
}

function marked(text: string, what: string) {   // the words looked for, marked
  const p = el('p'), low = text.toLowerCase();
  let at = 0;
  for (let i; what && (i = low.indexOf(what, at)) >= 0; at = i + what.length) p.append(text.slice(at, i), el('mark', text.slice(i, i + what.length)));
  p.append(text.slice(at));
  return p;
}

function draw() {
  const what = find.value.trim().toLowerCase();
  const fit = all.filter(m => (!only || m.cap === only) && (!kind.value || m.kind === +kind.value) &&
    (!what || m.text.toLowerCase().includes(what) || m.cap.includes(what))).reverse();
  const out: HTMLElement[] = [];
  let day = '';
  for (const m of fit.slice(0, shown)) {
    if (dayOf(m.at) !== day) { day = dayOf(m.at); out.push(el('h2', dayName(m.at))); }
    const a = el('article'), t = el('time', clock.format(m.at)) as HTMLTimeElement, d = el('div');
    t.dateTime = new Date(m.at).toISOString();
    a.append(t, m.text ? marked(m.text, what) : el('p', 'Tone only', 'tone'), d);
    if (only) d.append(el('span', m.cap));
    else {
      const b = el('button', m.cap) as HTMLButtonElement;
      b.type = 'button'; b.title = 'Only messages to this address';
      b.onclick = () => { only = m.cap; shown = STEP; draw(); scrollTo(0, 0); };
      d.append(b);
    }
    d.append(el('span', `${m.proto ? 'FLEX' : 'POCSAG'} ${m.rate}`));
    out.push(a);
  }
  if (fit.length > shown) {
    const b = el('button', `Show ${Math.min(STEP, fit.length - shown)} more`) as HTMLButtonElement;
    b.type = 'button'; b.onclick = () => { shown += STEP; draw(); };
    out.push(b);
  }
  list.replaceChildren(...out);
  $('tools').hidden = $('foot').hidden = !all.length;
  $('none').hidden = !!fit.length;
  $('none').textContent = all.length ? 'Nothing matches.' : 'No messages yet. They appear here as the radio hears them.';
  $('only').hidden = !only;
  $('only').firstElementChild!.textContent = `Address ${only}, ${fit.length} message${fit.length === 1 ? '' : 's'}`;
  $('count').textContent = `${all.length} message${all.length === 1 ? '' : 's'}, kept in this browser`;
}

function fresh(n: number) {                  // new ones while reading further down: say so, and leave the place alone
  waiting = n;
  $('fresh').hidden = !n;
  $('fresh').textContent = `${n} new message${n === 1 ? '' : 's'}`;
}

function save() { clearTimeout(saveAt); saveAt = setTimeout(() => radio.save?.(JSON.stringify({ gen, had, all })), 500); }

async function ask() {                       // what came after the last one
  if (asking) { again = true; return; }
  asking = true;
  try {
    for (let more = true; more;) {
      const lines = await radio.send(`w ${gen} ${had}`), now = Date.now(), got: Msg[] = [];
      const w = lines[0]?.split(' ');
      if (w?.[0] !== 'w') throw new Error('This page needs PAGER 1.1 on the radio.');
      const g = +w[1], count = +w[2];
      if (g !== gen) { gen = g; had = 0; }
      for (const l of lines.slice(1)) {
        if (l.startsWith('g ')) {
          const [, n, age, proto, rate, func, k, cap] = l.split(' ');
          got.push({ g, n: +n, at: now - +age, proto: +proto, rate: +rate, func: +func, kind: +k, cap, text: '' });
        } else if (l.startsWith('t |') && got.length) got[got.length - 1].text += l.slice(3, l.lastIndexOf('|'));
      }
      const add = got.filter(m => !all.some(x => x.g === m.g && x.n === m.n));
      if (got.length) had = got[got.length - 1].n; else had = count;
      if (add.length) {
        all = [...all, ...add].sort((a, b) => a.at - b.at).slice(-KEEP);
        save();
        if (scrollY > 200) fresh(waiting + add.length); else draw();
      }
      running = w[3] === '1';
      $('state').className = running ? 'on' : '';
      $('state').textContent = `${running ? 'Listening on' : 'Stopped at'} ${(+w[4] / 100000).toFixed(4)} MHz`;
      $('run').hidden = false;
      $('run').textContent = running ? 'Stop' : 'Listen';
      more = had < count;
    }
  } catch (e) {
    $('state').className = '';
    const m = (e as Error).message;
    $('state').textContent = m === 'no reply' ? 'The radio does not answer' : m === 'err' ? 'This page needs PAGER 1.1 on the radio.' : m;
  }
  asking = false;
  if (again) { again = false; ask(); }
}

find.oninput = kind.onchange = () => { shown = STEP; draw(); };
$('only').querySelector('button')!.onclick = () => { only = ''; draw(); };
$('fresh').onclick = () => { fresh(0); draw(); scrollTo(0, 0); };
addEventListener('scroll', () => { if (waiting && scrollY < 40) { fresh(0); draw(); } }, { passive: true });
$('run').onclick = async () => { await radio.send(running ? 'x' : 'l').catch(() => []); ask(); };
forget.onclick = () => {                     // pressed twice
  if (!forget.classList.toggle('sure')) { all = []; only = ''; find.value = ''; save(); draw(); }
  forget.textContent = forget.classList.contains('sure') ? 'Press again to delete' : 'Delete all';
};
forget.onblur = () => { forget.classList.remove('sure'); forget.textContent = 'Delete all'; };
radio.onMessage(t => { if (t === 'new') ask(); });

(async () => {
  try {                                      // gen and had: what was deleted here does not come back from the radio
    const old = JSON.parse((await radio.load?.()) || '{}');
    if (Array.isArray(old.all)) { all = old.all; gen = +old.gen || 0; had = +old.had || 0; }
  } catch { /* a new list */ }
  draw();
  await ask();
  setInterval(ask, 4000);
})();
