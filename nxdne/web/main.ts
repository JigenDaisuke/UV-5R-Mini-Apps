// The keys of the apps with -E in their name: the same file in each. What an app takes is in index.html: data-ciphers (its number in hex, its name,
// how many hex digits a key has; a fourth, the highest number, when the key is a plain decimal number, else 0; a fifth, 1: a call does not say which of its keys it wants) and data-ids (hex digits of a key ID; 0: no IDs).
// The page only ever sends keys; the app has no answer that holds one.
declare const radio: {
  send(text: string): Promise<string[]>;
  onMessage(fn: (text: string) => void): void;
};
type Cipher = { alg: string; name: string; digits: number; max: number; ids: boolean };

const $ = <T extends HTMLElement>(id: string): T => document.getElementById(id) as T;
const app = $('app');
const ciphers: Cipher[] = JSON.parse(app.dataset.ciphers!).map((c: any[]) => ({ alg: c[0], name: c[1], digits: c[2], max: c[3] || 0, ids: !c[4] && app.dataset.ids !== '0' }));
const idDigits = Number(app.dataset.ids);
const idMax = Number(app.dataset.idmax || 16 ** idDigits - 1);
const cipher = $<HTMLSelectElement>('cipher'), kid = $<HTMLInputElement>('kid'), key = $<HTMLInputElement>('key'), name = $<HTMLInputElement>('name');
let call: { alg: string; kid: string; state: string } | null = null, sure = '', listing = false;

for (const c of ciphers) cipher.add(new Option(c.name, c.alg));
if (!idDigits) { kid.parentElement!.hidden = true; $('kid-hint').hidden = true; }
const nameOf = (alg: string): string => ciphers.find(c => c.alg === alg)?.name || `type ${alg}`;
const hasId = (alg: string): boolean => ciphers.find(c => c.alg === alg)?.ids ?? idDigits > 0;
const now = (): Cipher => ciphers[cipher.selectedIndex];
const clean = (s: string): string => s.replace(/0x/gi, '').replace(/[\s:,.-]/g, '').toUpperCase();

function say(text: string, bad = false): void {
  $('say').textContent = text;
  $('say').className = bad ? 'bad' : '';
}
const why = (e: unknown): string => {
  const m = (e as Error).message;
  return m === 'err' ? 'The radio did not take it.' : m === 'the app is not open on the radio' ? 'The app is not open on the radio.' : `No answer: ${m}.`;
};

// a DES key's bytes have an odd number of ones each: one that has not may be a slip, or a key made without it
const oddBytes = (hex: string): boolean => (hex.match(/../g) || []).every(b => [...parseInt(b, 16).toString(2)].filter(x => x === '1').length % 2 === 1);

function look(): void {
  const c = now(), k = clean(key.value), id = clean(kid.value);
  kid.parentElement!.hidden = $('kid-hint').hidden = !c.ids;
  key.inputMode = c.max ? 'numeric' : 'text';
  if (c.max) $('count').textContent = `A number from 1 to ${c.max}`;
  else if (k && !/^[0-9A-F]*$/.test(k)) $('count').textContent = 'Only 0 to 9 and A to F';
  else $('count').textContent = `${k.length} of ${c.digits} digits` + (/DES/.test(c.name) && k.length === c.digits && !oddBytes(k) ? '. Its check bits are off: look for a wrong digit' : '');
  $('kid-hint').textContent = !id ? `In hex, up to ${idMax.toString(16).toUpperCase()}` : /^[0-9A-F]+$/.test(id) && parseInt(id, 16) <= idMax ? `In hex; ${parseInt(id, 16)} in decimal` : `Not an ID: hex, up to ${idMax.toString(16).toUpperCase()}`;
}
cipher.addEventListener('change', look);
kid.addEventListener('input', look);
key.addEventListener('input', look);
$<HTMLInputElement>('show').addEventListener('change', e => { key.type = (e.target as HTMLInputElement).checked ? 'text' : 'password'; });

$('add').addEventListener('submit', async e => {
  e.preventDefault();
  const c = now(), id = c.ids ? clean(kid.value) : '0';
  let k = clean(key.value);
  if (!/^[0-9A-F]+$/.test(id) || parseInt(id, 16) > idMax) { say('The key ID is not right.', true); kid.focus(); return; }
  if (c.max) {
    if (!/^[0-9]+$/.test(k) || Number(k) < 1 || Number(k) > c.max) { say(`The key is a number from 1 to ${c.max}.`, true); key.focus(); return; }
    k = Number(k).toString(16).toUpperCase().padStart(c.digits, '0');
  }
  if (!/^[0-9A-F]+$/.test(k) || k.length !== c.digits) { say(`The key has ${c.digits} digits, 0 to 9 and A to F.`, true); key.focus(); return; }
  if (/^0+$/.test(k)) { say('A key of zeros is no key.', true); key.focus(); return; }
  try {
    const r = await radio.send(`k+ ${c.alg} ${id} ${k} ${name.value.replace(/[^ -~]/g, '').trim()}`.trim());
    if (r.includes('full')) { say('The radio has no room for more keys. Delete one first.', true); return; }
    key.value = name.value = '';
    say('It is in the radio.');
    look();
  } catch (err) { say(why(err), true); }
  list();
});

function button(text: string, id: string, act: () => Promise<unknown>): HTMLButtonElement {
  const b = document.createElement('button');
  b.type = 'button';
  arm(b, text, id, act);
  return b;
}
// asked twice, on the button itself
function arm(b: HTMLButtonElement, text: string, id: string, act: () => Promise<unknown>): void {
  b.textContent = sure === id ? 'Sure? Press again' : text;
  b.classList.toggle('sure', sure === id);
  b.onclick = async () => {
    if (sure !== id) {
      sure = id;
      b.textContent = 'Sure? Press again';
      b.classList.add('sure');
      setTimeout(() => { if (sure === id) { sure = ''; list(); } }, 5000);
      return;
    }
    sure = '';
    try { await act(); say('Deleted.'); } catch (err) { say(why(err), true); }
    list();
  };
}

async function list(): Promise<void> {
  if (listing) return;
  listing = true;
  try {
    const lines = await radio.send('k'), ul = $('keys'), end = lines.find(l => l.startsWith('keys '))!.split(' ');
    ul.replaceChildren();
    for (const l of lines) {
      const m = /^key \d+ (\S+) (\S+) ?(.*)$/.exec(l);
      if (!m) continue;
      const li = document.createElement('li'), text = document.createElement('div'), small = document.createElement('small');
      text.textContent = m[3] || nameOf(m[1]);
      small.textContent = `${nameOf(m[1])}${hasId(m[1]) ? `, ID ${m[2].slice(-idDigits)} (${parseInt(m[2], 16)})` : ''}`;
      text.append(small);
      const b = button('Delete', `${m[1]} ${m[2]}`, () => radio.send(`k- ${m[1]} ${m[2]}`));
      b.setAttribute('aria-label', `Delete ${text.textContent}`);
      li.append(text, b);
      ul.append(li);
    }
    $('n').textContent = `(${end[1]} of ${end[2]})`;
    $('wipe').hidden = end[1] === '0';
    arm($('wipe') as HTMLButtonElement, 'Delete all keys', 'all', () => radio.send('k! all'));
    if (end[1] === '0') { const li = document.createElement('li'); li.textContent = 'No keys yet.'; ul.append(li); }
    if (end[3] === 'saving') say(`${$('say').textContent!.replace(/ Saving.*$/, '')} Saving: leave the app open a few seconds.`.trim());
    else if (end[3] === 'unkept') say('The radio cannot keep them: they last until the app is left. Update the radio, or put the app on again.', true);
  } catch (err) { say(why(err), true); }
  listing = false;
}

function heard(text: string): void {                       // "e CIPHER ID STATE"
  const [, alg, id, state] = text.split(' ');
  call = { alg, kid: id, state };
  const what = `${nameOf(alg)}${hasId(alg) ? `, key ID ${id.slice(-idDigits)}` : ''}`;
  $('call').textContent = state === 'clear' ? 'The call is not encrypted.' : state === 'key' ? `${what}: its key is here, so it plays.`
    : state === 'nokey' ? `${what}: no key for it, so it stays silent.` : 'No call heard yet.';
  $('use').hidden = state !== 'nokey' || !ciphers.some(c => c.alg === alg);
}
$('use').addEventListener('click', () => {
  if (!call) return;
  cipher.value = call.alg;
  kid.value = call.kid.slice(-idDigits || undefined);
  look();
  key.focus();
});

radio.onMessage(text => {
  if (text === 'saved') { if ($('say').className !== 'bad') say('Saved in the radio.'); }
  else if (text === 'unkept') list();
  else if (text.startsWith('e ')) heard(text);
});

look();
radio.send('e').then(r => heard(r[0])).catch(err => { $('call').textContent = why(err); });
list();
