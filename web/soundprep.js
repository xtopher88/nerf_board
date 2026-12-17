// Preparing a sound for the board, for index.html and phone.html: a card with the sound's waveform, where its ends are
// trimmed (by hand, or the silence below a threshold), its level set (peak or loudness target, or a gain), and its
// size and Bluetooth time shown before and after. The work is sound.js's (findTrim, prepare, size, encode).
//
//   BfxPrep.item(name, decoded, { bytes, from })  -> the sound and its settings; decoded is BfxSound.decode()'s result
//   BfxPrep.card(item, { upBps, onChange })      -> a DOM element that changes the item's settings as it is used
//   BfxPrep.result(item)                         -> BfxSound.prepare() of it: { pcm, gain, peak, rms, limited }
//   BfxPrep.encode(item, fmt)                    -> the file to send (fmt: BfxSound.getFormat() when not given)
//   BfxPrep.bytes(item, fmt)                     -> its size, without making it
//
// The last settings used (threshold, level and target) are kept in the browser as the next sound's.
(function (root) {
  'use strict';
  const S = root.BfxSound, RATE = S.RATE, KEY = 'bfx.prep';
  const DEF = { autoTrim: true, thrDb: -45, level: 'off', peakDb: -1, rmsDb: -16, gainDb: 0 };
  const kb = n => n < 1024 ? `${n} B` : n < 1048576 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1048576).toFixed(2)} MB`;
  const db = x => (x > 0 ? `${(20 * Math.log10(x)).toFixed(1)} dB` : '-∞ dB');
  const secs = (bytes, bps) => Math.max(1, Math.round(bytes / Math.max(1, bps)));
  const ms = n => `${(n / RATE).toFixed(2)} s`;
  function saved() { try { return JSON.parse(root.localStorage.getItem(KEY)) || {}; } catch (e) { return {}; } }
  function save(it) { try { root.localStorage.setItem(KEY, JSON.stringify({ autoTrim: it.autoTrim, thrDb: it.thrDb, level: it.level, peakDb: it.peakDb, rmsDb: it.rmsDb })); } catch (e) { /* not kept */ } }

  function item(name, d, extra = {}) {
    const it = { name, src: d, bytes: extra.bytes || 0, from: extra.from || '', ...DEF, ...saved(), start: 0, end: d.pcm.length };
    if (it.autoTrim) Object.assign(it, S.findTrim(d.pcm, it.thrDb));
    return it;
  }
  const result = it => S.prepare(it.src.pcm, it);
  const encode = (it, fmt = S.getFormat()) => S.encode(result(it).pcm, 1, fmt);
  const bytes = (it, fmt = S.getFormat()) => S.size(it.end - it.start, fmt);

  // Elements, without the pages' own helpers.
  function el(tag, props, ...kids) {
    const e = document.createElement(tag);
    for (const [k, v] of Object.entries(props || {})) {
      if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
      else if (k === 'class') e.className = v;
      else if (k === 'style') e.style.cssText = v;
      else if (k in e && typeof v !== 'string') e[k] = v;
      else e.setAttribute(k, v);
    }
    for (const c of kids.flat()) if (c != null && c !== false) e.append(c.nodeType ? c : String(c));
    return e;
  }
  function style() {
    if (document.getElementById('bfxPrepCss')) return;
    document.head.append(el('style', { id: 'bfxPrepCss' }, `
.bfxprep{display:flex;flex-direction:column;gap:6px;margin:6px 0}
.bfxprep canvas{width:100%;height:72px;background:#0e1115;border:1px solid var(--line);border-radius:6px;touch-action:none;cursor:ew-resize}
.bfxprep .r{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.bfxprep .r>input[type=range]{flex:1;min-width:90px}
.bfxprep .k{color:var(--muted);min-width:4.5em}
.bfxprep .v{min-width:4.5em;text-align:right;font-variant-numeric:tabular-nums}
.bfxprep .sz{color:var(--muted);font-size:13px}
.bfxprep .sz b{color:var(--text);font-weight:600}
.bfxprep select{width:auto;min-height:0}
.bfxprep .lim{color:var(--warn)}`));
  }

  // The waveform: the source's min and max per column, times the gain the settings give; outside the trim dimmed, past
  // full scale red, the threshold dashed.
  function draw(cv, it, r) {
    const w = cv.clientWidth || 300, hh = cv.clientHeight || 72, dpr = root.devicePixelRatio || 1;
    if (cv.width !== Math.round(w * dpr)) { cv.width = Math.round(w * dpr); cv.height = Math.round(hh * dpr); }
    const g = cv.getContext('2d'); g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, w, hh);
    const pcm = it.src.pcm, n = pcm.length, mid = hh / 2, sc = mid - 2;
    for (let x = 0; x < w; x++) {
      const a = Math.floor(x * n / w), b = Math.max(a + 1, Math.floor((x + 1) * n / w));
      let lo = 0, hi = 0; for (let i = a; i < b && i < n; i++) { const v = pcm[i]; if (v < lo) lo = v; if (v > hi) hi = v; }
      const inside = b > it.start && a < it.end;
      lo *= inside ? r.gain : 1; hi *= inside ? r.gain : 1;
      g.fillStyle = !inside ? '#3a4350' : (hi > 1 || lo < -1) ? '#ff6262' : '#4fa3ff';
      g.fillRect(x, mid - Math.min(1, hi) * sc, 1, Math.max(1, (Math.min(1, hi) - Math.max(-1, lo)) * sc));
    }
    if (it.autoTrim) {
      const t = S.dbToLin(it.thrDb) * sc; g.strokeStyle = '#e3a43a88'; g.setLineDash([3, 3]);
      g.beginPath(); g.moveTo(0, mid - t); g.lineTo(w, mid - t); g.moveTo(0, mid + t); g.lineTo(w, mid + t); g.stroke(); g.setLineDash([]);
    }
    g.fillStyle = '#d9dfe7';
    for (const p of [it.start, it.end]) g.fillRect(Math.round(p / Math.max(1, n) * w) - 1, 0, 2, hh);
  }

  function card(it, opt = {}) {
    style();
    const n = it.src.pcm.length, upBps = () => (typeof opt.upBps === 'function' ? opt.upBps() : opt.upBps) || 11000;
    const cv = el('canvas', { title: 'Drag the start or the end of the sound' });
    const startIn = el('input', { type: 'range', min: 0, max: n, step: 1, value: it.start }), endIn = el('input', { type: 'range', min: 0, max: n, step: 1, value: it.end });
    const startV = el('span', { class: 'v' }), endV = el('span', { class: 'v' });
    const autoIn = el('input', { type: 'checkbox', checked: it.autoTrim }), thrIn = el('input', { type: 'range', min: -75, max: -15, step: 1, value: it.thrDb }), thrV = el('span', { class: 'v' });
    const levelIn = el('select', {}, [['peak', 'Peak to'], ['rms', 'Loudness (RMS) to'], ['off', 'Gain']].map(([v, t]) => el('option', { value: v, selected: it.level === v }, t)));
    const tgtIn = el('input', { type: 'range', step: 0.5 }), tgtV = el('span', { class: 'v' });
    const lvl = el('span', {}), sz = el('div', { class: 'sz' });
    const tgtKey = () => (it.level === 'peak' ? 'peakDb' : it.level === 'rms' ? 'rmsDb' : 'gainDb');
    function setTarget() {
      const [lo, hi] = it.level === 'peak' ? [-12, 0] : it.level === 'rms' ? [-30, -6] : [-18, 18];
      tgtIn.min = lo; tgtIn.max = hi; tgtIn.value = it[tgtKey()];
    }
    function update(changed) {
      const r = result(it), f = S.getFormat(), after = bytes(it, f);
      startIn.value = it.start; endIn.value = it.end; startV.textContent = ms(it.start); endV.textContent = ms(it.end);
      thrV.textContent = `${it.thrDb} dB`; thrIn.disabled = !it.autoTrim;
      const t = it[tgtKey()]; tgtV.textContent = `${t > 0 && it.level === 'off' ? '+' : ''}${t} dB`;
      lvl.replaceChildren(`peak ${db(r.peak)}, RMS ${db(r.rms)}${it.level !== 'off' ? `, gain ${db(r.gain)}` : ''}`,
        r.limited ? el('span', { class: 'lim' }, ' (held back by the peak)') : '', r.peak >= 1 ? el('span', { class: 'lim' }, ' clips') : '');
      sz.replaceChildren('Before: ', el('b', {}, `${it.from ? it.from + ', ' : ''}${ms(n)}, ${kb(it.bytes)}`), `, about ${secs(it.bytes, upBps())} s to send. After: `,
        el('b', {}, `${ms(it.end - it.start)}, 22050 Hz mono ${f === 'pcm' ? '16-bit' : 'IMA ADPCM'}, ${kb(after)}`), `, about ${secs(after, upBps())} s.`);
      draw(cv, it, r);
      if (changed) { save(it); if (opt.onChange) opt.onChange(it); }
    }
    const retrim = () => { if (it.autoTrim) Object.assign(it, S.findTrim(it.src.pcm, it.thrDb)); };
    startIn.oninput = () => { it.start = Math.min(+startIn.value, it.end - 1); it.autoTrim = autoIn.checked = false; update(true); };
    endIn.oninput = () => { it.end = Math.max(+endIn.value, it.start + 1); it.autoTrim = autoIn.checked = false; update(true); };
    autoIn.onchange = () => { it.autoTrim = autoIn.checked; if (it.autoTrim) retrim(); else { it.start = 0; it.end = n; } update(true); };
    thrIn.oninput = () => { it.thrDb = +thrIn.value; retrim(); update(true); };
    levelIn.onchange = () => { it.level = levelIn.value; setTarget(); update(true); };
    tgtIn.oninput = () => { it[tgtKey()] = +tgtIn.value; update(true); };
    // Dragging on the waveform moves the nearer end.
    let drag = null;
    const at = e => { const b = cv.getBoundingClientRect(); return Math.round(Math.max(0, Math.min(1, (e.clientX - b.left) / Math.max(1, b.width))) * n); };
    cv.onpointerdown = e => { const p = at(e); drag = Math.abs(p - it.start) <= Math.abs(p - it.end) ? 'start' : 'end'; cv.setPointerCapture(e.pointerId); cv.onpointermove(e); };
    cv.onpointermove = e => {
      if (!drag) return; const p = at(e);
      if (drag === 'start') it.start = Math.min(p, it.end - 1); else it.end = Math.max(p, it.start + 1);
      it.autoTrim = autoIn.checked = false; update(true);
    };
    cv.onpointerup = cv.onpointercancel = () => { drag = null; };
    const play = el('button', { type: 'button', class: 'small', onclick: () => preview(it) }, '▶ Try it here');
    const box = el('div', { class: 'bfxprep' }, cv,
      el('div', { class: 'r' }, el('span', { class: 'k' }, 'Start'), startIn, startV),
      el('div', { class: 'r' }, el('span', { class: 'k' }, 'End'), endIn, endV),
      el('div', { class: 'r' }, el('label', { class: 'chk', title: 'Cut the quiet parts at both ends: everything below the dashed lines' }, autoIn, el('span', {}, ' Trim silence below')), thrIn, thrV),
      el('div', { class: 'r' }, el('span', { class: 'k' }, 'Level'), levelIn, tgtIn, tgtV),
      el('div', { class: 'r' }, el('span', { class: 'sz' }, lvl), el('span', { style: 'flex:1' }), play),
      sz);
    setTarget();
    box.refresh = () => update(false);
    requestAnimationFrame(() => update(false));   // the canvas has its size once it is in the page
    update(false);
    return box;
  }

  // Plays the prepared sound in this browser.
  function preview(it) {
    const AC = root.AudioContext || root.webkitAudioContext; if (!AC) return;
    preview.ctx ||= new AC();
    const ctx = preview.ctx, r = result(it), b = ctx.createBuffer(1, Math.max(1, r.pcm.length), RATE);
    b.getChannelData(0).set(r.pcm);
    try { preview.src && preview.src.stop(); } catch (e) { /* ended */ }
    const src = ctx.createBufferSource(); src.buffer = b; src.connect(ctx.destination); src.start(); preview.src = src;
  }

  root.BfxPrep = { item, card, result, encode, bytes, preview };
})(typeof self !== 'undefined' ? self : globalThis);
