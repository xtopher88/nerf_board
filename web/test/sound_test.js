// Tests web/sound.js without a browser: the IMA ADPCM encoder and decoder against ffmpeg's (the vectors in
// firmware/test/host/data, which the C++ host tests check the board's decoder against too), WAV headers, trimming
// and levelling, sizes, and the placeholder sounds.
//
//   node web/test/sound_test.js                (any Node 18 or later; emsdk has one)
//   node web/test/sound_test.js --write-js     (writes data/ima_js.wav again from the encoder; then decode it with
//                                               ffmpeg -i ima_js.wav -f s16le ima_js.ffmpeg.s16 and run both tests)
'use strict';
const fs = require('fs');
const path = require('path');
const S = require('../sound.js');

const DATA = path.join(__dirname, '..', '..', 'firmware', 'test', 'host', 'data');
let fails = 0, checks = 0;
function check(cond, msg) { checks++; if (!cond) { fails++; console.log('  FAIL', msg); } }
const read = n => new Uint8Array(fs.readFileSync(path.join(DATA, n)));
const s16 = u8 => new Int16Array(u8.buffer.slice(u8.byteOffset, u8.byteOffset + (u8.length & ~1)));
const firstDiff = (a, b, n) => { for (let i = 0; i < n; i++) if (a[i] !== b[i]) return i; return -1; };
const toI16 = f32 => Int16Array.from(f32, v => Math.round(v * 32768));

// The same made-up signal as the ffmpeg vectors' source (data/README in test_wav.cpp's comment): read from ima_mono.wav's
// own decoding is not the source, so the encoder test makes its own.
function signal(n) {
  const out = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    const t = i / 22050;
    let l = 0.6 * Math.sin(2 * Math.PI * (200 + 30000 * t) * t) + 0.2 * Math.sin(i * 1.7) * Math.sin(i * 0.31);
    if (i > 900 && i < 1000) l = Math.floor(i / 7) % 2 ? 0.98 : -0.98;
    out[i] = l;
  }
  return out;
}

function adpcmVectors() {
  for (const [file, ref, ch] of [['ima_mono.wav', 'ima_mono.ffmpeg.s16', 1], ['ima_stereo.wav', 'ima_stereo.ffmpeg.s16', 2]]) {
    const u8 = read(file), r = s16(read(ref)), hd = S.wavHeader(u8);
    check(hd.adpcm && hd.ch === ch && hd.frames === 2000 && hd.plays && hd.best === (ch === 1), `${file}: header ${JSON.stringify(hd)}`);
    const w = S.decodeWav(u8), got = toI16(w.pcm);
    const want = ch === 1 ? r : Int16Array.from({ length: r.length / 2 }, (_, i) => Math.trunc((r[2 * i] + r[2 * i + 1]) / 2));
    check(w.frames === 2000, `${file}: ${w.frames} frames`);
    check(firstDiff(got, want, 2000) === -1, `${file}: decodes as ffmpeg does (first difference at ${firstDiff(got, want, 2000)})`);
  }
  // The JS encoder's own vector: checked in, decoded by ffmpeg.
  const js = read('ima_js.wav'), ref = s16(read('ima_js.ffmpeg.s16')), w = S.decodeWav(js);
  check(firstDiff(toI16(w.pcm), ref, w.frames) === -1, 'ima_js.wav: this decoder and ffmpeg agree');
  const again = S.encodeAdpcm(signal(2000));
  check(again.length === js.length && again.every((x, i) => x === js[i]), 'the encoder still makes ima_js.wav byte for byte');
}

function adpcmRoundTrip() {
  const x = signal(22050);
  const u8 = S.encodeAdpcm(x), hd = S.wavHeader(u8);
  check(hd.adpcm && hd.rate === 22050 && hd.ch === 1 && hd.bits === 4 && hd.blockAlign === 512 && hd.spb === 1017, 'ADPCM header');
  check(hd.frames === 22050 && hd.ms === 1000 && hd.best, `ADPCM length ${hd.frames} frames, ${hd.ms} ms`);
  check(u8.length === S.size(22050, 'adpcm'), `size() ${S.size(22050, 'adpcm')} = the file ${u8.length}`);
  check(S.encodeWav(x).length === S.size(22050, 'pcm'), 'size() for PCM');
  const ratio = S.encodeWav(x).length / u8.length;
  check(ratio > 3.85 && ratio < 4.1, `ADPCM is a quarter of PCM (${ratio.toFixed(2)}:1, with its block headers)`);
  // The quality on a sound-like signal (tones with an envelope, as a blaster sound), not the vectors' aliased chirp.
  const tone = Float32Array.from({ length: 22050 }, (_, i) => Math.exp(-i / 8000) * (0.5 * Math.sin(i * 2 * Math.PI * 440 / 22050) + 0.3 * Math.sin(i * 2 * Math.PI * 1250 / 22050)));
  const y = S.decodeWav(S.encodeAdpcm(tone)).pcm;
  x.set(tone);
  let e = 0, p = 0; for (let i = 0; i < x.length; i++) { e += (x[i] - y[i]) ** 2; p += x[i] ** 2; }
  const snr = 10 * Math.log10(p / e);
  check(snr > 30, `ADPCM round trip SNR ${snr.toFixed(1)} dB`);
  // Silence and a single frame.
  const z = S.decodeWav(S.encodeAdpcm(new Float32Array(1000))).pcm;
  check(z.length === 1000 && z.every(v => Math.abs(v) < 0.001), 'ADPCM silence stays silent');
  check(S.decodeWav(S.encodeAdpcm(new Float32Array([0.5]))).frames === 1, 'ADPCM of one frame');
  // PCM 16 and 8-bit, stereo, decodeWav.
  const pcm = S.decodeWav(S.encodeWav(new Float32Array([0, 0.5, -0.5])));
  check(pcm.rate === 22050 && pcm.frames === 3 && Math.abs(pcm.pcm[1] - 0.5) < 1e-3, 'decodeWav PCM 16');
  const st = new Uint8Array(44 + 4); st.set(S.encodeWav(new Float32Array(1)).subarray(0, 44));
  const dv = new DataView(st.buffer); dv.setUint16(22, 2, true); dv.setUint16(32, 2, true); dv.setUint16(34, 8, true); dv.setUint32(40, 4, true); st.set([255, 128, 0, 128], 44);
  const s8 = S.decodeWav(st);
  check(s8 && s8.frames === 2 && Math.abs(s8.pcm[0] - 127 / 256) < 1e-3 && Math.abs(s8.pcm[1] + 0.5) < 1e-3, 'decodeWav 8-bit stereo, downmixed');
}

async function toBoard() {
  const x = signal(5000), pcm = S.encodeWav(x), ad = S.encodeAdpcm(x);
  check(await S.toBoard(ad, 'adpcm') === ad, 'an ADPCM 22050 Hz mono file is sent as it is');
  check(await S.toBoard(ad, 'pcm') === ad, '... also when PCM is asked for (it would only grow)');
  check(await S.toBoard(pcm, 'pcm') === pcm, 'a 16-bit 22050 Hz mono file is sent as it is when PCM is asked for');
  const conv = await S.toBoard(pcm, 'adpcm'), want = S.encodeAdpcm(S.decodeWav(pcm).pcm);
  check(S.wavHeader(conv).adpcm && conv.length === want.length && conv.every((v, i) => v === want[i]), 'and made ADPCM when ADPCM is asked for');
  check(S.getFormat() === 'adpcm', 'ADPCM is the default format');
  const ph = S.placeholderWav('fire1.wav');
  check(S.wavHeader(ph).adpcm && ph.every((v, i) => v === S.placeholderWav('fire1.wav')[i]), 'placeholders are ADPCM by default, the same bytes every time');
  check(S.wavHeader(S.placeholderWav('fire1.wav', 'pcm')).bits === 16, 'or 16-bit PCM');
}

function trimAndLevel() {
  const n = 22050, x = new Float32Array(n);
  for (let i = 5000; i < 15000; i++) x[i] = 0.25 * Math.sin(i / 5);
  for (let i = 0; i < 5000; i++) x[i] = 0.001 * Math.sin(i);   // -60 dB hiss before
  const t = S.findTrim(x, -45, 10);
  check(Math.abs(t.start - (5000 - 220)) <= 120 && Math.abs(t.end - (15000 + 220)) <= 120, `findTrim ${t.start}..${t.end}`);
  check(S.findTrim(x, -70, 0).start < 200, 'a lower threshold keeps the hiss');
  check(S.findTrim(new Float32Array(100), -45).end === 100, 'all silence: kept whole');
  let p = S.prepare(x, { ...t, level: 'peak', peakDb: -1 });
  check(Math.abs(S.linToDb(p.peak) + 1) < 0.01 && p.pcm.length === t.end - t.start, `peak to -1 dB: ${S.linToDb(p.peak).toFixed(2)}`);
  check(p.pcm[0] === 0 && Math.abs(p.pcm[p.pcm.length - 1]) < 1e-6, 'a fade where it was cut');
  p = S.prepare(x, { ...t, level: 'rms', rmsDb: -20 });
  check(Math.abs(S.linToDb(p.rms) + 20) < 0.3 && !p.limited, `RMS to -20 dB: ${S.linToDb(p.rms).toFixed(2)}`);
  p = S.prepare(x, { ...t, level: 'rms', rmsDb: -3 });
  check(p.limited && p.peak <= S.dbToLin(-0.1) + 1e-6, 'an RMS target that would clip is limited by the peak');
  p = S.prepare(x, { level: 'off', gainDb: 6 });
  check(Math.abs(p.gain - 1.995) < 0.01 && p.pcm.length === n && p.pcm[0] === x[0] * p.gain, 'gain in dB, nothing trimmed, no fade');
}

// The sound library beside this repository (blaster-fx-sounds), when it is there: its index.json passes the pages'
// checks (library.js) and every sound in it decodes to the length the index gives.
function library() {
  const dir = path.join(__dirname, '..', '..', '..', 'blaster-fx-sounds');
  if (!fs.existsSync(path.join(dir, 'index.json'))) { console.log('  (no ../blaster-fx-sounds: library not checked)'); return; }
  const Lib = require('../library.js');
  const raw = JSON.parse(fs.readFileSync(path.join(dir, 'index.json'), 'utf8')), n = raw.sounds.length;
  const ix = Lib.check(raw);
  check(ix.sounds.length === n && n > 0, `library: all ${n} sounds pass the page's checks`);
  for (const s of ix.sounds) {
    const w = S.decodeWav(new Uint8Array(fs.readFileSync(path.join(dir, s.file))));
    check(w && w.rate === 22050 && Math.abs(w.frames / 22.05 - s.ms) <= 1, `library: ${s.id} decodes (${w && w.frames} frames, index says ${s.ms} ms)`);
  }
  for (const p of ix.packs) check(Object.values(p.sounds).every(id => ix.sounds.some(s => s.id === id)) && fs.existsSync(path.join(dir, p.profile)), `library: pack ${p.id} is whole`);
  check(!Lib.safePath('../x.wav') && !Lib.safePath('/x.wav') && !Lib.safePath('a//b.wav') && Lib.safePath('sounds/a.wav'), 'library: paths must stay in its folder');
}

(async () => {
  if (process.argv.includes('--write-js')) { fs.writeFileSync(path.join(DATA, 'ima_js.wav'), S.encodeAdpcm(signal(2000))); console.log('wrote ima_js.wav'); return; }
  adpcmVectors();
  adpcmRoundTrip();
  await toBoard();
  trimAndLevel();
  library();
  console.log(fails ? `sound_test: ${fails} of ${checks} checks FAILED` : `sound_test: ok (${checks} checks)`);
  process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
