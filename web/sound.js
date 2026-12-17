// Sounds for the board, shared by index.html and phone.html: converting any sound file to what the board plays (mono,
// 22050 Hz, IMA ADPCM or 16-bit PCM WAV), trimming and levelling it, the simulator's placeholder sounds made up from a
// file name, and reading WAV headers.
//
//   BfxSound.decode(arrayBuffer)      -> { pcm: Float32Array at 22050 Hz, peak, ch, ms }   (WAV here; else the browser)
//   BfxSound.decodeWav(u8)            -> { pcm: Float32Array mono at the file's rate, rate, ch, frames } (PCM, ADPCM, float)
//   BfxSound.encodeWav(pcm, gain)     -> Uint8Array, a mono 22050 Hz 16-bit WAV
//   BfxSound.encodeAdpcm(pcm, gain)   -> Uint8Array, a mono 22050 Hz IMA ADPCM WAV (4:1, 512-byte blocks, fact chunk)
//   BfxSound.encode(pcm, gain, fmt)   -> either, by fmt: 'adpcm' (the default, getFormat()) or 'pcm'
//   BfxSound.toBoard(u8, fmt)         -> the file as the board plays it best: kept as it is if it already is, else converted
//   BfxSound.placeholder(name)        -> Float32Array at 22050 Hz: the made-up sound for a name (no browser needed)
//   BfxSound.placeholderWav(name, fmt)-> Uint8Array WAV of it, the same bytes every time
//   BfxSound.wavHeader(u8, size)      -> { tag, ch, rate, bits, pcm, adpcm, plays, ms, best } or { bad }
//   BfxSound.levels(pcm, a, b)        -> { peak, rms } of pcm[a..b)
//   BfxSound.findTrim(pcm, thrDb)     -> { start, end }: the sound without the silence at its ends
//   BfxSound.prepare(pcm, opts)       -> { pcm, gain, peak, rms, limited }: trimmed, levelled (peak or RMS target), faded
//   BfxSound.size(frames, fmt)        -> the file's size in bytes, without making it
//
// Node loads it for the tests (web/test/sound_test.js, link_test.js).
(function (root) {
  'use strict';
  const RATE = 22050;
  const MAX_BYTES = 2 * 1048576;   // the firmware's largest clip after conversion (audio/README.md)
  const clamp = (v, a, b) => Math.max(a, Math.min(b, v));

  function strHash(s) { let x = 2166136261; for (const c of s) { x ^= c.charCodeAt(0); x = Math.imul(x, 16777619); } return x >>> 0; }
  function mulberry32(a) { return () => { a |= 0; a = a + 0x6D2B79F5 | 0; let t = Math.imul(a ^ a >>> 15, 1 | a); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; }; }

  // ---------- WAV ----------
  // The header of a WAV file (the first few hundred bytes are enough), and its length from the file's size.
  function wavHeader(u8, size) {
    if (size == null && u8) size = u8.length;
    const t = (o, n) => String.fromCharCode(...u8.subarray(o, o + n));
    if (!(u8 instanceof Uint8Array) || u8.length < 12 || t(0, 4) !== 'RIFF' || t(8, 4) !== 'WAVE') return { bad: 'not a WAV file' };
    const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
    let o = 12, fmt = null, data = null, fact = 0;
    while (o + 8 <= u8.length) {
      const id = t(o, 4), len = dv.getUint32(o + 4, true);
      if (id === 'fmt ' && o + 24 <= u8.length) {
        fmt = { tag: dv.getUint16(o + 8, true), ch: dv.getUint16(o + 10, true), rate: dv.getUint32(o + 12, true), blockAlign: dv.getUint16(o + 20, true), bits: dv.getUint16(o + 22, true) };
        if (fmt.tag === 0xFFFE && len >= 40 && o + 34 <= u8.length) fmt.tag = dv.getUint16(o + 32, true);   // WAVEFORMATEXTENSIBLE: the real tag
        if (fmt.tag === 0x11 && len >= 20 && o + 28 <= u8.length) fmt.spb = dv.getUint16(o + 26, true);
      }
      if (id === 'fact' && o + 12 <= u8.length) fact = dv.getUint32(o + 8, true);
      if (id === 'data') { data = { at: o + 8, len }; break; }
      o += 8 + len + (len & 1);
    }
    if (!fmt) return { bad: 'no format in its header' };
    const bytes = Math.max(0, data ? Math.min(data.len, size - data.at) : size - 44);
    const pcm = fmt.tag === 1, adpcm = fmt.tag === 0x11 && fmt.bits === 4 && fmt.blockAlign > 4 * fmt.ch;
    let frames;
    if (adpcm) {
      const head = 4 * fmt.ch, full = (fmt.blockAlign - head) * 2 / fmt.ch + 1, spb = fmt.spb = Math.min(fmt.spb || full, full);
      const per = n => n < head ? 0 : Math.min(spb, 1 + Math.floor((Math.min(n, fmt.blockAlign) - head) / head) * 8);
      frames = Math.floor(bytes / fmt.blockAlign) * spb + per(bytes % fmt.blockAlign);
      if (fact && fact < frames) frames = fact;
    } else frames = Math.floor(bytes / Math.max(1, fmt.ch * fmt.bits / 8));
    const plays = (pcm && (fmt.bits === 8 || fmt.bits === 16) || adpcm) && (fmt.ch === 1 || fmt.ch === 2) && fmt.rate >= 4000 && fmt.rate <= 96000;
    return { ...fmt, pcm, adpcm, plays, frames, data, ms: Math.round(frames / Math.max(1, fmt.rate) * 1000),
      best: fmt.rate === RATE && fmt.ch === 1 && (pcm && fmt.bits === 16 || adpcm) };
  }
  // The sample data of a WAV the board plays (PCM 8 or 16-bit, IMA ADPCM 4-bit, 32-bit float too), mono at its own rate:
  // stereo as (L + R) / 2, as the board downmixes. null if it is not one. The ADPCM decoder is the board's (wav.cpp).
  function decodeWav(u8) {
    const hd = wavHeader(u8);
    if (hd.bad || !hd.data || !(hd.ch === 1 || hd.ch === 2)) return null;
    const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength), at = hd.data.at, ch = hd.ch;
    const len = Math.min(hd.data.len, u8.length - at);
    let out;
    if (hd.adpcm) {
      const ba = hd.blockAlign, frames = hd.frames, i16 = new Int16Array(frames);
      let done = 0;
      for (let o = 0; o < len && done < frames; o += ba) done += imaDecodeBlock(u8.subarray(at + o, at + Math.min(len, o + ba)), ch, hd.spb, i16, done, frames - done);
      out = new Float32Array(done); for (let i = 0; i < done; i++) out[i] = i16[i] / 32768;
    } else if (hd.pcm && (hd.bits === 16 || hd.bits === 8) || hd.tag === 3 && hd.bits === 32) {
      const bps = hd.bits / 8, frames = Math.floor(len / (bps * ch));
      const rd = hd.bits === 16 ? o => dv.getInt16(o, true) / 32768 : hd.bits === 8 ? o => (u8[o] - 128) / 128 : o => dv.getFloat32(o, true);
      out = new Float32Array(frames);
      for (let i = 0, o = at; i < frames; i++, o += bps * ch) out[i] = ch === 1 ? rd(o) : (rd(o) + rd(o + bps)) / 2;
    } else return null;
    return { pcm: out, rate: hd.rate, ch, frames: out.length };
  }

  // ---------- IMA ADPCM (format 0x0011) ----------
  // The board decodes it as it loads a sound (components/audio/wav.cpp, the same decoder), so a sound takes a quarter of
  // the drive and a quarter of the Bluetooth time. Blocks of 512 bytes: a 4-byte header with the first sample and the
  // step index, then 1016 samples as nibbles, 1017 frames in all (46 ms at 22050 Hz).
  const IMA_STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
    20350, 22385, 24623, 27086, 29794, 32767];
  const IMA_INDEX = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8];
  const ADPCM_BLOCK = 512, ADPCM_SPB = (ADPCM_BLOCK - 4) * 2 + 1;
  // One nibble through the reference decoder; st = { s: sample, i: step index }. Returns the new sample.
  function imaStep(st, nib) {
    const step = IMA_STEP[st.i];
    let d = step >> 3;
    if (nib & 4) d += step; if (nib & 2) d += step >> 1; if (nib & 1) d += step >> 2;
    st.s = clamp(st.s + (nib & 8 ? -d : d), -32768, 32767);
    st.i = clamp(st.i + IMA_INDEX[nib], 0, 88);
    return st.s;
  }
  function imaDecodeBlock(b, ch, spb, out, at, max) {
    const head = 4 * ch; if (b.length < head) return 0;
    const n = Math.min(max, spb, 1 + Math.floor((b.length - head) / head) * 8);
    const st = [0, 1].slice(0, ch).map(c => ({ s: (b[4 * c] | b[4 * c + 1] << 8) << 16 >> 16, i: Math.min(88, b[4 * c + 2]) }));
    out[at] = ch === 1 ? st[0].s : Math.trunc((st[0].s + st[1].s) / 2);
    if (ch === 1) {
      for (let i = 1, p = 4; i < n; i += 2, p++) { out[at + i] = imaStep(st[0], b[p] & 15); if (i + 1 < n) out[at + i + 1] = imaStep(st[0], b[p] >> 4); }
    } else {
      const a = new Int16Array(8), c = new Int16Array(8);
      for (let i = 1, p = 8; i < n; i += 8, p += 8) {
        for (let k = 0; k < 4; k++) { a[2 * k] = imaStep(st[0], b[p + k] & 15); a[2 * k + 1] = imaStep(st[0], b[p + k] >> 4); c[2 * k] = imaStep(st[1], b[p + 4 + k] & 15); c[2 * k + 1] = imaStep(st[1], b[p + 4 + k] >> 4); }
        for (let k = 0; k < 8 && i + k < n; k++) out[at + i + k] = Math.trunc((a[k] + c[k]) / 2);
      }
    }
    return n;
  }
  // The nibble for x from state st: the reference encoder's, or one step larger when that lands nearer (both are
  // checked through the decoder, which st then follows, so encoder and decoder never drift apart).
  function imaNibble(st, x) {
    const step = IMA_STEP[st.i]; let diff = x - st.s, nib = 0;
    if (diff < 0) { nib = 8; diff = -diff; }
    let m = 0, s = step;
    for (const bit of [4, 2, 1]) { if (diff >= s) { m |= bit; diff -= s; } s >>= 1; }
    let best = nib | m;
    if (m < 7) {
      const t1 = { ...st }, t2 = { ...st };
      if (Math.abs(imaStep(t2, nib | (m + 1)) - x) < Math.abs(imaStep(t1, best) - x)) best = nib | (m + 1);
    }
    imaStep(st, best);
    return best;
  }
  // Float samples (-1..1) times gain, as a mono 22050 Hz IMA ADPCM WAV. The last block is filled out by holding the last
  // sample; the fact chunk gives the real length, which the board's decoder keeps to.
  function encodeAdpcm(f32, gain = 1) {
    const n = f32.length, blocks = Math.max(1, Math.ceil(n / ADPCM_SPB)), dataLen = blocks * ADPCM_BLOCK;
    const b = new Uint8Array(60 + dataLen), d = new DataView(b.buffer);
    const tag = (o, x) => { for (let i = 0; i < x.length; i++) b[o + i] = x.charCodeAt(i); };
    tag(0, 'RIFF'); d.setUint32(4, 52 + dataLen, true); tag(8, 'WAVEfmt '); d.setUint32(16, 20, true);
    d.setUint16(20, 0x11, true); d.setUint16(22, 1, true); d.setUint32(24, RATE, true); d.setUint32(28, Math.round(RATE * ADPCM_BLOCK / ADPCM_SPB), true);
    d.setUint16(32, ADPCM_BLOCK, true); d.setUint16(34, 4, true); d.setUint16(36, 2, true); d.setUint16(38, ADPCM_SPB, true);
    tag(40, 'fact'); d.setUint32(44, 4, true); d.setUint32(48, n, true); tag(52, 'data'); d.setUint32(56, dataLen, true);
    const x = new Int16Array(blocks * ADPCM_SPB);
    for (let i = 0; i < x.length; i++) x[i] = Math.round(clamp((i < n ? f32[i] : n ? f32[n - 1] : 0) * gain, -1, 1) * 32767);
    // The first block's step index: near the size of the first changes, so the start is not smeared while it adapts.
    let i0 = 0; { let m = 0; for (let i = 1; i < Math.min(x.length, 16); i++) m = Math.max(m, Math.abs(x[i] - x[i - 1])); while (i0 < 88 && IMA_STEP[i0] < m / 2) i0++; }
    const st = { s: 0, i: i0 };
    for (let k = 0; k < blocks; k++) {
      const o = 60 + k * ADPCM_BLOCK, f = k * ADPCM_SPB;
      st.s = x[f]; d.setInt16(o, st.s, true); b[o + 2] = st.i; b[o + 3] = 0;
      for (let j = 1, p = o + 4; j < ADPCM_SPB; j += 2, p++) b[p] = imaNibble(st, x[f + j]) | imaNibble(st, x[f + j + 1]) << 4;
    }
    return b;
  }
  // The file's size for a sound of `frames` frames, without making it.
  const size = (frames, fmt = getFormat()) => fmt === 'pcm' ? 44 + frames * 2 : 60 + Math.max(1, Math.ceil(frames / ADPCM_SPB)) * ADPCM_BLOCK;
  // How sounds go to the board: 'adpcm' (a quarter of the size; the default) or 'pcm' (16-bit, as it was recorded).
  // Kept in the browser, for both pages.
  const FORMAT_KEY = 'bfx.soundFormat';
  function getFormat() { try { return root.localStorage && root.localStorage.getItem(FORMAT_KEY) === 'pcm' ? 'pcm' : 'adpcm'; } catch (e) { return 'adpcm'; } }
  function setFormat(f) { try { root.localStorage.setItem(FORMAT_KEY, f === 'pcm' ? 'pcm' : 'adpcm'); } catch (e) { /* not kept */ } }
  const encode = (f32, gain = 1, fmt = getFormat()) => fmt === 'pcm' ? encodeWav(f32, gain) : encodeAdpcm(f32, gain);

  // ---------- trim and level ----------
  const dbToLin = db => Math.pow(10, db / 20);
  const linToDb = x => x > 0 ? 20 * Math.log10(x) : -Infinity;
  function levels(pcm, a = 0, b = pcm.length) {
    let peak = 0, sum = 0;
    for (let i = a; i < b; i++) { const v = Math.abs(pcm[i]); if (v > peak) peak = v; sum += v * v; }
    return { peak, rms: b > a ? Math.sqrt(sum / (b - a)) : 0 };
  }
  // Where the sound starts and ends: the first and last 5 ms window whose peak is over thrDb (dBFS), with padMs kept
  // before and after. A sound that never gets over the threshold is kept whole.
  function findTrim(pcm, thrDb = -45, padMs = 10) {
    const thr = dbToLin(thrDb), w = Math.round(RATE * 0.005), pad = Math.round(RATE * padMs / 1000), n = pcm.length;
    const loud = i => { for (let k = i; k < Math.min(n, i + w); k++) if (Math.abs(pcm[k]) > thr) return true; return false; };
    let a = 0; while (a < n && !loud(a)) a += w;
    if (a >= n) return { start: 0, end: n };
    let b = n; while (b > a && !loud(Math.max(0, b - w))) b -= w;
    return { start: Math.max(0, a - pad), end: Math.min(n, b + pad) };
  }
  // A sound made ready for the board: pcm[start..end), with a 3 ms fade where it was cut, times a gain from `level`:
  // 'peak' brings the peak to peakDb, 'rms' brings the RMS (loudness) to rmsDb but never lets the peak past -0.1 dBFS
  // (limited: true), 'off' applies gainDb. opts: { start, end, level, peakDb = -1, rmsDb = -16, gainDb = 0 }.
  function prepare(pcm, o = {}) {
    const a = clamp(Math.round(o.start ?? 0), 0, pcm.length), b = clamp(Math.round(o.end ?? pcm.length), a, pcm.length);
    const lv = levels(pcm, a, b), ceil = dbToLin(-0.1);
    let gain = o.level === 'peak' ? (lv.peak > 0 ? dbToLin(o.peakDb ?? -1) / lv.peak : 1)
      : o.level === 'rms' ? (lv.rms > 0 ? dbToLin(o.rmsDb ?? -16) / lv.rms : 1) : dbToLin(o.gainDb ?? 0);
    let limited = false;
    if (o.level === 'rms' && lv.peak * gain > ceil) { gain = ceil / lv.peak; limited = true; }
    const out = new Float32Array(b - a), f = Math.round(RATE * 0.003);
    for (let i = 0; i < out.length; i++) {
      let g = gain;
      if (a > 0 && i < f) g *= i / f;
      if (b < pcm.length && out.length - 1 - i < f) g *= (out.length - 1 - i) / f;
      out[i] = clamp(pcm[a + i] * g, -1, 1);
    }
    return { pcm: out, gain, peak: lv.peak * gain, rms: lv.rms * gain, limited, start: a, end: b };
  }

  // Float samples (-1..1) times gain, as a mono 22050 Hz 16-bit WAV.
  function encodeWav(f32, gain = 1) {
    const n = f32.length, b = new Uint8Array(44 + n * 2), d = new DataView(b.buffer);
    const tag = (o, x) => { for (let i = 0; i < x.length; i++) b[o + i] = x.charCodeAt(i); };
    tag(0, 'RIFF'); d.setUint32(4, 36 + n * 2, true); tag(8, 'WAVEfmt '); d.setUint32(16, 16, true); d.setUint16(20, 1, true); d.setUint16(22, 1, true);
    d.setUint32(24, RATE, true); d.setUint32(28, RATE * 2, true); d.setUint16(32, 2, true); d.setUint16(34, 16, true); tag(36, 'data'); d.setUint32(40, n * 2, true);
    for (let i = 0; i < n; i++) d.setInt16(44 + i * 2, Math.round(clamp(f32[i] * gain, -1, 1) * 32767), true);
    return b;
  }

  // ---------- converting (browser) ----------
  // Any file the browser can decode (WAV, MP3, OGG, M4A ...), to mono float samples at 22050 Hz: an OfflineAudioContext
  // resamples it as it decodes, and a one-channel destination mixes it to mono.
  // A WAV file this file can read (PCM, IMA ADPCM, float) is decoded here, so it needs no browser when it already is at
  // 22050 Hz, and an ADPCM file works in any browser.
  async function decode(buf) {
    const u8 = ArrayBuffer.isView(buf) ? new Uint8Array(buf.buffer, buf.byteOffset, buf.byteLength) : new Uint8Array(buf);
    const w = decodeWav(u8);
    const OAC = root.OfflineAudioContext || root.webkitOfflineAudioContext;
    let pcm, ch, ms;
    if (w && w.rate === RATE) ({ pcm, ch } = w);
    else {
      if (!OAC) throw new Error('this browser cannot convert sounds (no OfflineAudioContext)');
      let dec;
      if (w) { dec = new OAC(1, 1, RATE).createBuffer(1, Math.max(1, w.frames), w.rate); dec.getChannelData(0).set(w.pcm); }
      else dec = await new OAC(1, 1, RATE).decodeAudioData(u8.slice().buffer);
      const ctx = new OAC(1, Math.max(1, Math.ceil(dec.duration * RATE)), RATE);
      const src = ctx.createBufferSource();
      src.buffer = dec; src.connect(ctx.destination); src.start();
      pcm = (await ctx.startRendering()).getChannelData(0); ch = w ? w.ch : dec.numberOfChannels;
    }
    ms = Math.round(pcm.length / RATE * 1000);
    let peak = 0; for (let i = 0; i < pcm.length; i++) peak = Math.max(peak, Math.abs(pcm[i]));
    return { pcm, peak, ch, ms };
  }
  // A sound file as the board plays it best. A file that already is mono 22050 Hz, IMA ADPCM, or 16-bit PCM when that
  // is the format asked for, goes as it is (the same bytes, so a file on the board can be recognised as unchanged);
  // anything else is converted. An ADPCM file is not made PCM again: that would only make it bigger.
  async function toBoard(u8, fmt = getFormat()) {
    const hd = wavHeader(u8.subarray(0, Math.min(u8.length, 512)), u8.length);
    if (hd.best && (hd.adpcm || fmt === 'pcm')) return u8;
    const d = await decode(u8);
    return encode(d.pcm, 1, fmt);
  }

  // ---------- placeholder sounds ----------
  // Made up from the file name, so a profile can be tried, in the simulator or on the board, before it has its own sounds.
  // The same name always gives the same sound.
  function placeholder(name) {
    const s = String(name).toLowerCase().replace(/\.[a-z0-9]+$/, '');
    const rnd = mulberry32(strHash(s)); const noise = () => rnd() * 2 - 1;
    const v = 0.85 + rnd() * 0.3, SR = RATE;
    let ph = 0, lp = 0; const osc = f => { ph += 2 * Math.PI * f / SR; return Math.sin(ph); };
    const kind = /shut|power_?down|off/.test(s) ? 'down' : /boot|power|start/.test(s) ? 'up' : /big|boom|heavy/.test(s) ? 'boom'
      : /charge/.test(s) ? 'charge' : /empty|click|dry/.test(s) ? 'click' : /reload|rack|cock|load/.test(s) ? 'reload'
      : /hum|idle|loop|ambient/.test(s) ? 'hum' : /stun|electric/.test(s) ? 'stun' : /fire|shot|shoot|pew|blast|laser|zap/.test(s) ? 'zap'
      : /mode|switch|select|beep/.test(s) ? 'mode' : /low|batt|warn|alarm/.test(s) ? 'warn' : /scan|aim|target|lock/.test(s) ? 'scan'
      : /spin|whoosh|swing|flick|shake|sparkle/.test(s) ? 'whoosh' : 'beep';
    const R = {
      zap: [0.22, t => (Math.tanh(osc(1700 * v * Math.exp(-t * 13) + 160) * 3) * 0.55 + noise() * 0.15 * Math.exp(-t * 40)) * Math.exp(-t * 9)],
      stun: [0.35, t => { const o = osc(900 * v + 300 * Math.sin(t * 90)); return (Math.sign(o) * 0.3 + noise() * 0.25) * Math.exp(-t * 7); }],
      boom: [0.8, t => { lp += (noise() - lp) * (0.25 * Math.exp(-t * 3) + 0.02); return (lp * 1.6 + osc(110 * Math.exp(-t * 2.5) + 35) * 0.6) * Math.exp(-t * 4.5); }],
      charge: [1.2, t => osc(180 * Math.pow(7, t / 1.2) * v + 8 * Math.sin(t * 40)) * 0.35 * Math.min(1, t * 4)],
      click: [0.05, t => noise() * 0.7 * Math.exp(-t * 250) + osc(2400) * 0.5 * Math.exp(-t * 150)],
      reload: [0.5, t => { let y = 0; for (const c of [0, 0.09, 0.32]) { const d = t - c; if (d >= 0 && d < 0.04) y += noise() * Math.exp(-d * 220) * 0.8; }
        if (t > 0.12 && t < 0.28) y += noise() * 0.25 * (Math.sin(t * 2 * Math.PI * 45) > 0.6 ? 1 : 0.1); return y; }],
      hum: [2.0, t => (Math.sin(2 * Math.PI * 110 * t) + 0.5 * Math.sin(2 * Math.PI * 220 * t) + 0.25 * Math.sin(2 * Math.PI * 330 * t)) * 0.22 * (1 + 0.15 * Math.sin(2 * Math.PI * 2 * t))],
      up: [0.8, t => osc(150 * Math.pow(6, Math.min(t, 0.6) / 0.6)) * 0.4 * Math.min(1, t * 20) * (t > 0.6 ? Math.exp(-(t - 0.6) * 12) : 1)
        + (t > 0.55 ? Math.sin(2 * Math.PI * 1320 * t) * 0.25 * Math.exp(-(t - 0.55) * 6) : 0)],
      down: [0.8, t => osc(900 * Math.pow(0.1, t / 0.8)) * 0.4 * (1 - t / 0.8)],
      mode: [0.18, t => (t < 0.06 ? Math.sin(2 * Math.PI * 880 * t) : t > 0.09 && t < 0.15 ? Math.sin(2 * Math.PI * 1320 * t) : 0) * 0.35],
      warn: [0.5, t => ((t % 0.17) < 0.1 ? Math.sin(2 * Math.PI * 440 * t) : 0) * 0.4],
      scan: [0.5, t => osc(600 + 600 * Math.abs(Math.sin(Math.PI * t / 0.25))) * 0.25 * Math.sin(Math.PI * t / 0.5)],
      whoosh: [0.6, t => { lp += (noise() - lp) * (0.05 + 0.4 * Math.sin(Math.PI * t / 0.6)); return lp * 0.9 * Math.sin(Math.PI * t / 0.6); }],
      beep: [0.12, t => Math.sin(2 * Math.PI * 660 * v * t) * 0.35],
    };
    const [dur, f] = R[kind]; const n = Math.round(dur * SR);
    const ch = new Float32Array(n);
    for (let i = 0; i < n; i++) ch[i] = clamp(f(i / SR), -1, 1);
    if (kind !== 'hum') { const e = Math.round(SR * 0.003); for (let i = 0; i < e && i < n; i++) { ch[i] *= i / e; ch[n - 1 - i] *= i / e; } }
    return ch;
  }
  const placeholderWav = (name, fmt = getFormat()) => encode(placeholder(name), 1, fmt);

  const api = { RATE, MAX_BYTES, ADPCM_BLOCK, ADPCM_SPB, wavHeader, decodeWav, encodeWav, encodeAdpcm, encode, size, getFormat, setFormat, decode, toBoard,
    levels, findTrim, prepare, dbToLin, linToDb, placeholder, placeholderWav, strHash, mulberry32 };
  root.BfxSound = api;
  if (typeof module === 'object' && module.exports) module.exports = api;
})(typeof self !== 'undefined' ? self : globalThis);
