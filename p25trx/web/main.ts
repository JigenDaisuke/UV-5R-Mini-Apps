// P25 Phase 1 voice for the radio app "P25 TRX": sound -> IMBE (imbe.wasm) -> voice units -> the bytes the app sends.
// SPDX-License-Identifier: GPL-3.0-or-later
// The page of the app P25 TRX (docs/WEB-APPS.md of the firmware): one file, so the framing and the page are here together.
// The frame layout is from the published description (TIA-102.BAAA), as p25.rs (MIT) and mbelib (ISC) write it.

const ID = { nac: 0x2A5, tg: 1, src: 1 };      // network code, talkgroup, this radio: the page's settings
const GOLAY = [0x63a, 0x31d, 0x7b4, 0x3da, 0x1ed, 0x6cc, 0x366, 0x1b3, 0x6e3, 0x54b, 0x49f, 0x475];
const HAM = [0x7f08, 0x78e4, 0x66d2, 0x55b1];
// where each of the eight code words lies in the 72 dibits of a voice frame: [first dibit, bits, starting on the high bit]
const RUN = [[[0, 23, 1]], [[69, 1, 0], [0, 22, 0]], [[66, 2, 0], [1, 21, 1]], [[64, 3, 0], [1, 20, 0]],
             [[61, 4, 0], [2, 11, 1]], [[35, 13, 0], [2, 2, 0]], [[8, 15, 0]], [[53, 7, 1]]];
const LEN = [23, 23, 23, 23, 15, 15, 15, 7];

const parity = v => { let n = 0; for (; v; v &= v - 1) n ^= 1; return n; };
function golay(d) {                                   // 12 data bits -> 23
  let e = 0;
  for (let i = 0; i < 12; i++) if (d >> (11 - i) & 1) e ^= GOLAY[i];
  return d * 2048 + e;
}
function hamming(d) {                                 // 11 data bits -> 15
  for (let p = 0; p < 16; p++) { const b = d << 4 | p; if (!HAM.some(g => parity(b & g))) return b; }
  throw new Error('hamming');
}

// eight code words u0..u7 -> the 144 bits of a voice frame
function voiceBits(u) {
  const words = [golay(u[0]), golay(u[1]), golay(u[2]), golay(u[3]), hamming(u[4]), hamming(u[5]), hamming(u[6]), u[7] & 127];
  let pr = 16 * u[0];
  for (let w = 1; w < 7; w++)                         // the scrambling, seeded by the first word
    for (let j = LEN[w] - 1; j >= 0; j--) { pr = (173 * pr + 13849) & 0xFFFF; words[w] ^= (pr >> 15) << j; }
  const out = new Uint8Array(144);
  for (let w = 0; w < 8; w++) {
    let n = 0;
    for (let [at, count, hi] of RUN[w])
      for (let i = 0; i < count; i++, n++, at += 3, hi ^= 1) out[at * 2 + (hi ? 0 : 1)] = words[w] >> (LEN[w] - 1 - n) & 1;
  }
  return out;
}

const bits = (v, n) => Array.from({ length: n }, (_, i) => Number(BigInt(v) >> BigInt(n - 1 - i) & 1n));
const dibits = b => Array.from({ length: b.length / 2 }, (_, i) => b[2 * i] * 2 + b[2 * i + 1]);

function nid(duid) {
  const v = BigInt(ID.nac << 4 | duid);
  let r = v << 47n;
  for (let i = 62n; i > 46n; i--) if (r >> i & 1n) r ^= 0o6331141367235453n << (i - 47n);
  return (v << 47n | r) << 1n;
}
// sync, network code and data, with a status symbol after every 35
function frame(duid, data) {
  const d = [...dibits(bits(0x5575F5FF77FFn, 48)), ...dibits(bits(nid(duid), 64)), ...data], out = [];
  for (let k = 0; k < d.length;) out.push(out.length % 36 === 35 ? 2 : d[k++]);
  while (out.length % 36 !== 35) out.push(0);
  out.push(2);
  return out;
}
// the radio app takes the symbols -3 -1 +1 +3 as 0..3, four a byte, the first lowest
function pack(dib) {
  const sym = dib.map(d => [2, 3, 1, 0][d]);
  const out = new Uint8Array(Math.ceil(sym.length / 4));
  sym.forEach((s, i) => { out[i >> 2] |= s << (2 * (i & 3)); });
  return out;
}
function ham10(h) {
  let x = h << 4;
  [14, 13, 11, 7, 3, 12].forEach((c, i) => { if (h >> (5 - i) & 1) x ^= c; });
  return x;
}

// Reed-Solomon over GF(64), x^6+x+1, roots a^1..a^n: the parity of link control (12) and encryption sync (8), in hexbits
const EXP = [], LOG = [];
for (let i = 0, a = 1; i < 63; i++) { EXP[i] = a; LOG[a] = i; a <<= 1; if (a & 64) a ^= 0x43; }
const mul = (a, b) => a && b ? EXP[(LOG[a] + LOG[b]) % 63] : 0;
function rs(data, n) {
  let g = [1];
  for (let i = 1; i <= n; i++) { const h = [...g, 0]; for (let k = 0; k < g.length; k++) h[k + 1] ^= mul(g[k], EXP[i]); g = h; }
  const r = new Array(n).fill(0);
  for (const d of data) { const f = d ^ r.shift(); r.push(0); for (let k = 0; k < n; k++) r[k] ^= mul(f, g[k + 1]); }
  return r;
}
function withParity(data, n) {                       // bits -> the same with its parity behind
  const hex = [];
  for (let i = 0; i < data.length; i += 6) hex.push(parseInt(data.slice(i, i + 6).join(''), 2));
  return data.concat(...rs(hex, n).map(v => bits(v, 6)));
}
const lc = () => withParity(bits(BigInt(ID.tg) << 24n | BigInt(ID.src), 72), 12);   // link control: a group call
const ES = withParity(bits(0x80n << 16n, 96), 8);     // encryption sync: none

// the n'th voice unit of a call: nine voice frames -> 216 bytes, 180 ms on the air
function unit(n, nine) {
  const odd = n & 1, info = odd ? ES : lc();
  const total = new Uint8Array(1680 - 112);
  [400, 584, 768, 952, 1136, 1320].forEach((at, g) => {
    let k = at - 112;
    for (let h = g * 4; h < g * 4 + 4; h++)
      for (const b of bits(ham10(parseInt(info.slice(h * 6, h * 6 + 6).join(''), 2)), 10)) total[k++] = b;
  });
  [112, 256, 440, 624, 808, 992, 1176, 1360, 1536].forEach((at, i) => total.set(voiceBits(nine[i]), at - 112));
  return pack(frame(odd ? 10 : 5, dibits(Array.from(total))));
}
const end = () => pack(frame(3, []));          // the terminator

// The encoder. wasm: the bytes of imbe.wasm. Returns encode(160 samples of 8 kHz sound) -> the eight code words.
async function encoder(wasm) {
  const none = () => 8;                               // it only ever prints a banner: "no such file", so it gives up
  const { instance } = await WebAssembly.instantiate(wasm, {
    wasi_snapshot_preview1: { fd_close: none, fd_fdstat_get: none, fd_seek: none, fd_write: none },
  });
  const x = instance.exports;
  x._initialize?.();
  return samples => {
    new Int16Array(x.memory.buffer, x.pcm(), 160).set(samples);
    return Array.from(new Uint16Array(x.memory.buffer, x.encode(), 8));
  };
}

// Sound in, voice units out: push(samples) takes any amount of 8 kHz sound; finish() ends the call.
function caller(encode, send) {
  let held = [], nine = [], n = 0;
  const frames = () => {
    while (held.length >= 160) {
      nine.push(encode(Int16Array.from(held.splice(0, 160))));
      if (nine.length === 9) { send(unit(n++, nine)); nine = []; }
    }
  };
  return {
    push(samples) { for (const s of samples) held.push(s); frames(); },
    finish() {
      do this.push(new Int16Array(160 - held.length % 160 || 160)); while (nine.length || n < 2);   // the radio keys on two units
      send(end());
      const sent = n;
      held = []; n = 0;
      return sent;
    },
  };
}

// ---------------------------------------------------------------- the page
const $ = id => document.getElementById(id);
const say = (text, warn) => { $('status').textContent = text; $('status').className = warn ? 'warn' : ''; };
const sleep = ms => new Promise(r => setTimeout(r, ms));
const MAX_S = 55;                                     // the radio unkeys by itself at 60
let ready = false, encode = null, call = null, talking = false, held = false, busy = false, timer = 0, units = 0, onAir = false;
let queue = Promise.resolve();

radio.onMessage(m => { if (m === 'on') onAir = true; });

// one voice unit to the radio app, as two lines
async function sendUnit(bytes) {
  if (units === 2) for (let i = 0; i < 20 && !onAir; i++) await sleep(10);   // over the cable the app takes over first
  for (let i = 0; i < bytes.length; i += 108) await radio.post('d ' + btoa(String.fromCharCode(...bytes.subarray(i, i + 108))));
  units++;
}
function begin() {
  units = 0;
  onAir = false;
  queue = Promise.resolve();
  call = caller(encode, bytes => { queue = queue.then(() => sendUnit(bytes)); });
}
async function finish() {
  const n = call.finish();
  call = null;
  try {
    await queue;
    say('Sent ' + (n * 0.18).toFixed(1) + ' seconds.');
  } catch (e) {
    say('Sending failed: ' + e.message, true);
  }
}
// A quiet microphone is turned up (at most 12 times), and the bar shows what arrives
let loud = 0;
const hear = samples => {
  let peak = 0;
  for (const v of samples) peak = Math.max(peak, Math.abs(v));
  loud = Math.max(peak, loud * 0.995);                 // falls over a few seconds
  const gain = Math.max(1, Math.min(12, 20000 / (loud || 1)));
  $('level').value = peak;
  if (talking && call) call.push(Int16Array.from(samples, v => Math.max(-32768, Math.min(32767, v * gain))));
};

async function press() {
  if (busy || !encode) return;
  held = busy = true;
  try { await radio.mic(hear); } catch (e) { busy = false; return say('No microphone: ' + e.message, true); }
  // The first press only asks for the microphone: a question on the screen can swallow the finger being lifted
  if (!ready) { ready = true; held = busy = false; return say('Microphone ready. Now hold the button and talk.'); }
  if (!held) { busy = false; return say('Ready.'); }
  begin();
  talking = true;
  $('talk').classList.add('on');
  say('On the air. Talk now.');
  timer = setTimeout(release, MAX_S * 1000);
}
async function release() {
  held = false;
  if (!talking) return;
  talking = false;
  clearTimeout(timer);
  $('talk').classList.remove('on');
  await finish();
  busy = false;
}
const talk = $('talk');
talk.addEventListener('pointerdown', e => { e.preventDefault(); try { talk.setPointerCapture(e.pointerId); } catch { /* */ } press(); });
talk.addEventListener('pointerup', release);
talk.addEventListener('pointercancel', release);
talk.addEventListener('contextmenu', e => e.preventDefault());

$('file').onchange = async e => {
  const f = e.target.files[0];
  e.target.value = '';
  if (!f || busy || !encode) return;
  busy = true;
  try {
    const off = new OfflineAudioContext(1, 8000, 8000);
    const audio = await off.decodeAudioData(await f.arrayBuffer());
    const n = Math.min(audio.length, MAX_S * 8000);
    const pcm = Int16Array.from(audio.getChannelData(0).subarray(0, n), v => Math.max(-32768, Math.min(32767, Math.round(v * 32767))));
    say('Sending ' + f.name + '...');
    begin();
    const t0 = performance.now();
    for (let i = 0; i < pcm.length; i += 1440) {      // as fast as it would be spoken
      call.push(pcm.subarray(i, i + 1440));
      await sleep(Math.max(0, t0 + (i / 1440 + 1) * 180 - performance.now()));
    }
    await finish();
  } catch (err) {
    say('Could not send that file: ' + err.message, true);
  }
  busy = false;
};

// The settings, kept by the site in this browser
const FIELDS = { nac: [16, 0, 0xFFF], tg: [10, 1, 0xFFFF], src: [10, 1, 0xFFFFFF] };     // base, lowest, highest
const text = k => ID[k].toString(FIELDS[k][0]).toUpperCase();
function take(k, value) {
  const [base, low, high] = FIELDS[k], v = parseInt(value, base);
  if (v >= low && v <= high) ID[k] = v;
}
for (const k in FIELDS) {
  $(k).value = text(k);
  $(k).onchange = () => { take(k, $(k).value); $(k).value = text(k); radio.save?.(JSON.stringify(ID)); };
}
radio.load?.().then(s => { const v = JSON.parse(s); for (const k in FIELDS) { if (v[k] >= FIELDS[k][1] && v[k] <= FIELDS[k][2]) ID[k] = v[k]; $(k).value = text(k); } }).catch(() => {});

radio.asset('imbe.wasm').then(encoder).then(e => {
  encode = e;
  $('talk').disabled = false;
  say('Ready.');
}).catch(e => say('The voice encoder did not load: ' + e.message, true));

// Listen: what the radio receives, played on this phone. The website does it; this is its button, here on the page
const hearing = on => { $('hear').classList.toggle('on', on); $('hear').textContent = on ? 'Listening. Tap to stop' : 'Listen on this phone'; };
if (radio.listen) {
  let on = false;
  $('hear').hidden = false;
  $('hear').onclick = async () => {
    try { on = await radio.listen(!on); hearing(on); } catch { say('Listen is not available on this connection.', true); }
  };
  radio.listen().then(v => hearing(on = v)).catch(() => {});
}
