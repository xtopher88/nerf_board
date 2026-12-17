// The block editor for profile format 2 (docs/blocks.md), shared by index.html and phone.html.
//
//   BfxBlocks.decompile(profile) -> doc   format 2 JSON to the editor's document
//   BfxBlocks.compile(doc) -> profile     and back
//   BfxBlocks.define(Blockly)             registers the blocks (in a browser, once Blockly has loaded)
//   new BfxBlocks.Editor(div, opts)       the editor: a bar to pick the Main page or a page, and one Blockly canvas
//   BfxBlocks.pathIds(canvasJson)         the engine's block paths ("do.3.then.0") -> Blockly block ids, for watching
//
// Running and watching (all optional, the host decides where things run): opts.board() says whether a board is
// connected; onStartPage(name) (▶, simulator), onRunOnBoard(name), onFire(i, start, src) (a start block, by its place
// in main.starts), onStopAll(src), onSetVar(name, value, src), onLive(on), onWatch(src) with src '', 'sim' or
// 'board' (opts.sim false: no simulator to watch). The host feeds editor.watch({src, t, rec, drop, snap}) with the
// trace (engine/trace.h) of what it watches.
//
// A doc is { settings, idle, order, main, pages }: settings is the profile without "main" and "pages" (name, vars,
// motions ...); idle is the Idle page's name; order lists the page names; main and pages[name] are Blockly's own save
// JSON for each canvas. That JSON stays in the browser. The board gets only format 2.
//
// compile and decompile work on Blockly's JSON alone, so Node tests them without Blockly (web/test/blocks_test.js):
// compile(decompile(p)) gives p back, key order aside. Anything the blocks cannot show (an unknown block, an unknown
// key) becomes a "JSON" block that keeps it as text.
'use strict';
(function (root) {

const MAIN_X = 20, STEP_Y = 110;
const clone = o => JSON.parse(JSON.stringify(o));
const isObj = v => v && typeof v === 'object' && !Array.isArray(v);

// ---------- the blocks, as data ----------

// Statement blocks: the format 2 key, the block type, and the other keys it shows as fields.
const SOUND_KEYS = ['sound', 'gain', 'loop', 'channel', 'wait'];
const LIGHT_KEYS = ['light', 'color', 'color2', 'leds', 'ms', 'period_ms', 'for_ms', 'layer', 'value'];
const KNOWN_KEYS = {
  sound: SOUND_KEYS, light: LIGHT_KEYS, stop: ['stop'], wait: ['wait'], wait_for: ['wait_for', 'ms'], wait_until: ['wait_until', 'ms'],
  set: ['set', 'to'], change: ['change', 'by', 'wrap'], if: ['if', 'then', 'else'], repeat: ['repeat', 'do'], repeat_while: ['repeat_while', 'do'],
  together: ['together', 'until'], goto: ['goto'], start: ['start', 'restart'], end: ['end'], power: ['power'],
};
const BLOCK_KEYS = ['sound', 'light', 'stop', 'set', 'change', 'if', 'repeat', 'repeat_while', 'together', 'goto', 'start', 'end', 'power',
  'wait_for', 'wait_until', 'wait'];
const kindOf = b => isObj(b) ? BLOCK_KEYS.find(k => k in b) : undefined;
const START_KEYS = ['on', 'ms', 's', 'if', 'page', 'restart'];
const PAGE_KEYS = ['kind', 'priority', 'do', 'stopped'];

const CMP = ['==', '!=', '<', '<=', '>', '>='], LOGIC = ['and', 'or'], MATH = ['+', '-', '*', '/', '%', 'min', 'max'];
const FLAT = new Set(['and', 'or', '+', '*', 'min', 'max']);  // n-ary: nested blocks of the same operator are one list
const numText = v => v === undefined ? '' : String(v);
const FX = ['solid', 'pulse', 'chase', 'sparkle', 'flicker', 'rainbow', 'bar', 'ramp', 'flash', 'fade', 'muzzle', 'sweep', 'off'];
const isColour = v => typeof v === 'string' && /^#([0-9a-fA-F]{3}|[0-9a-fA-F]{6})$/.test(v);
// The keys a block shows as number fields: each must be a number or absent, or the block is kept as JSON.
const numsOk = (b, keys) => keys.every(k => b[k] === undefined || (typeof b[k] === 'number' && Number.isFinite(b[k])));
const strsOk = (b, keys) => keys.every(k => b[k] === undefined || typeof b[k] === 'string');
const textNum = s => { s = String(s ?? '').trim(); if (s === '') return undefined; const n = Number(s); return Number.isFinite(n) ? n : s; };

// ---------- decompile: format 2 -> doc ----------

function exprBlock(v) {
  if (typeof v === 'number') return { type: 'bfx_num', fields: { N: v } };
  if (typeof v === 'string') return { type: 'bfx_get', fields: { NAME: v } };
  if (Array.isArray(v) && typeof v[0] === 'string') {
    const op = v[0], a = v.slice(1);
    const pair = (type, x, y) => ({ type, fields: { OP: op }, inputs: { A: { block: exprBlock(x) }, B: { block: exprBlock(y) } } });
    if (CMP.includes(op) && a.length === 2) return pair('bfx_compare', a[0], a[1]);
    if ((LOGIC.includes(op) || MATH.includes(op)) && a.length >= 2) {
      const type = LOGIC.includes(op) ? 'bfx_logic' : 'bfx_math';
      if (!FLAT.has(op) && a.length !== 2) return { type: 'bfx_raw_value', fields: { JSON: JSON.stringify(v) } };
      // Left-nested, so compile's flattening gives the same list back.
      let b = pair(type, a[0], a[1]);
      for (let i = 2; i < a.length; i++) b = { type, fields: { OP: op }, inputs: { A: { block: b }, B: { block: exprBlock(a[i]) } } };
      return b;
    }
    if (op === 'not' && a.length === 1) return { type: 'bfx_not', inputs: { A: { block: exprBlock(a[0]) } } };
    if (op === 'random' && a.length === 2) return { type: 'bfx_random', inputs: { A: { block: exprBlock(a[0]) }, B: { block: exprBlock(a[1]) } } };
  }
  return { type: 'bfx_raw_value', fields: { JSON: JSON.stringify(v) } };
}
// A value input with a number in a shadow block (so a number can be typed straight in), or a block.
const valueIn = v => typeof v === 'number' ? { shadow: { type: 'bfx_num', fields: { N: v } } } : { block: exprBlock(v) };

function chain(list, ctx) {
  let first = null, last = null;
  for (const b of Array.isArray(list) ? list : []) {
    const blk = stmtBlock(b, ctx);
    if (!first) first = blk; else last.next = { block: blk };
    last = blk;
  }
  return first;
}
const stmts = (list, ctx) => { const c = chain(list, ctx); return c ? { block: c } : undefined; };
const raw = b => ({ type: 'bfx_raw', fields: { JSON: JSON.stringify(b) } });

function stmtBlock(b, ctx) {
  const k = kindOf(b);
  if (!k || Object.keys(b).some(x => !KNOWN_KEYS[k].includes(x))) return raw(b);
  const inputs = {};
  const put = (name, v) => { if (v) inputs[name] = v; };
  if (!numsOk(b, ['gain', 'ms', 'period_ms', 'for_ms']) || !strsOk(b, ['channel', 'leds', 'layer', 'value', 'set', 'change', 'goto', 'start', 'wait_for', 'stop']))
    return raw(b);
  switch (k) {
    case 'sound': {
      const many = Array.isArray(b.sound);
      if (!many && typeof b.sound !== 'string') return raw(b);
      if (many && b.sound.some(s => typeof s !== 'string' || s.includes(','))) return raw(b);
      if (!many) ctx.sounds.add(b.sound); else b.sound.forEach(s => ctx.sounds.add(s));
      if (b.channel === '') return raw(b);
      const f = { GAIN: numText(b.gain), LOOP: !!b.loop, CHANNEL: b.channel ?? '', WAIT: !!b.wait };
      if ((b.loop !== undefined && typeof b.loop !== 'boolean') || (b.wait !== undefined && typeof b.wait !== 'boolean') ||
          b.loop === false || b.wait === false) return raw(b);
      return many ? { type: 'bfx_sound_any', fields: { FILES: b.sound.join(', '), ...f } } : { type: 'bfx_sound', fields: { FILE: b.sound, ...f } };
    }
    case 'light':
      if (!FX.includes(b.light) || (b.color !== undefined && !isColour(b.color)) || (b.color2 !== undefined && !isColour(b.color2)) ||
          (b.layer !== undefined && b.layer !== 'base' && b.layer !== 'top') || b.leds === '' || b.value === '' || b.channel === '') return raw(b);
      return { type: 'bfx_light', fields: { EFFECT: b.light, COLOR: b.color ?? '', LEDS: b.leds ?? '', MS: numText(b.ms), PERIOD: numText(b.period_ms),
        FOR: numText(b.for_ms), COLOR2: b.color2 ?? '', LAYER: b.layer ?? '', VALUE: b.value ?? '' } };
    case 'stop': return { type: 'bfx_stop', fields: { TARGET: String(b.stop) } };
    case 'wait': return { type: 'bfx_wait', inputs: { MS: valueIn(b.wait) } };
    case 'wait_for': return { type: 'bfx_wait_for', fields: { EVENT: String(b.wait_for), MS: numText(b.ms) } };
    case 'wait_until': return { type: 'bfx_wait_until', fields: { MS: numText(b.ms) }, inputs: { COND: { block: exprBlock(b.wait_until) } } };
    case 'set': return { type: 'bfx_set', fields: { VAR: String(b.set) }, inputs: { TO: valueIn(b.to) } };
    case 'change':
      if (b.by === undefined || b.wrap === false) return raw(b);
      return { type: 'bfx_change', fields: { VAR: String(b.change), WRAP: !!b.wrap }, inputs: { BY: valueIn(b.by) } };
    case 'if': {
      if (!Array.isArray(b.then)) return raw(b);
      put('COND', { block: exprBlock(b.if) }); put('THEN', stmts(b.then, ctx));
      if (b.else === undefined) return { type: 'bfx_if', inputs };
      if (!Array.isArray(b.else)) return raw(b);
      put('ELSE', stmts(b.else, ctx));
      return { type: 'bfx_ifelse', inputs };
    }
    case 'repeat': if (!Array.isArray(b.do)) return raw(b); put('N', valueIn(b.repeat)); put('DO', stmts(b.do, ctx)); return { type: 'bfx_repeat', inputs };
    case 'repeat_while':
      if (!Array.isArray(b.do)) return raw(b);
      put('COND', { block: exprBlock(b.repeat_while) }); put('DO', stmts(b.do, ctx)); return { type: 'bfx_repeat_while', inputs };
    case 'together': {
      const br = b.together;
      if (!Array.isArray(br) || !br.length || br.length > 6 || br.some(x => !Array.isArray(x)) || (b.until !== undefined && b.until !== 'any')) return raw(b);
      br.forEach((x, i) => put('B' + i, stmts(x, ctx)));
      return { type: 'bfx_together', extraState: { branches: br.length }, fields: { N: String(br.length), UNTIL: b.until === 'any' ? 'any' : 'all' }, inputs };
    }
    case 'goto': return { type: 'bfx_goto', fields: { PAGE: String(b.goto) } };
    case 'start': if (b.restart === false) return raw(b); return { type: 'bfx_start', fields: { PAGE: String(b.start), RESTART: !!b.restart } };
    case 'end': return b.end === true ? { type: 'bfx_end' } : raw(b);
    case 'power': return b.power === 'off' ? { type: 'bfx_power_off' } : raw(b);
  }
  return raw(b);
}

function startBlock(s, i) {
  const at = { x: MAIN_X, y: 20 + i * STEP_Y };
  if (!isObj(s) || Object.keys(s).some(k => !START_KEYS.includes(k)) || s.restart === false || typeof s.on !== 'string' ||
      ('ms' in s && 's' in s) || ('ms' in s && !/\.held$/.test(s.on)) || ('s' in s && s.on !== 'idle') || !numsOk(s, ['ms', 's']) ||
      typeof s.page !== 'string') return { ...raw(s), type: 'bfx_raw_start', ...at };
  const time = 'ms' in s ? numText(s.ms) : 's' in s ? numText(s.s) : '';
  const blk = { type: 'bfx_when', ...at, fields: { EVENT: s.on, TIME: time, PAGE: String(s.page ?? ''), RESTART: !!s.restart } };
  if ('if' in s) blk.inputs = { COND: { block: exprBlock(s.if) } };
  return blk;
}

function decompile(P) {
  P = isObj(P) ? P : {};
  const ctx = { sounds: new Set() };
  const settings = {};
  for (const [k, v] of Object.entries(P)) if (k !== 'main' && k !== 'pages') settings[k] = clone(v);
  const main = isObj(P.main) ? P.main : {};
  const mainExtra = {};
  for (const [k, v] of Object.entries(main)) if (k !== 'idle' && k !== 'starts') mainExtra[k] = clone(v);
  const doc = { settings, idle: typeof main.idle === 'string' ? main.idle : '', order: [], pages: {}, mainExtra, layout: true };
  doc.main = { blocks: { languageVersion: 0, blocks: (Array.isArray(main.starts) ? main.starts : []).map(startBlock) } };
  for (const [name, pg] of Object.entries(isObj(P.pages) ? P.pages : {})) {
    doc.order.push(name);
    const p = isObj(pg) ? pg : {};
    const top = { type: 'bfx_page', x: 20, y: 20, deletable: false, fields: { NAME: name, KIND: p.kind === 'background' ? 'background' : 'state',
      PRIORITY: String(p.priority ?? 1) }, inputs: {} };
    const extra = {};
    for (const [k, v] of Object.entries(p)) if (!PAGE_KEYS.includes(k)) extra[k] = v;
    if (p.kind !== undefined && p.kind !== 'state' && p.kind !== 'background') extra.kind = p.kind;
    if (p.priority !== undefined && !(Number.isInteger(p.priority) && p.priority >= 1 && p.priority <= 5)) extra.priority = p.priority;
    // Whether the file says kind and priority, so a page written without them comes back without them.
    top.extraState = { kind: 'kind' in p, priority: 'priority' in p, stopped: 'stopped' in p, extra: Object.keys(extra).length ? extra : undefined };
    const d = stmts(p.do, ctx), st = stmts(p.stopped, ctx);
    if (d) top.inputs.DO = d;
    if (st) top.inputs.STOPPED = st;
    doc.pages[name] = { blocks: { languageVersion: 0, blocks: [top] } };
  }
  doc.sounds = [...ctx.sounds];
  return doc;
}

// ---------- compile: doc -> format 2 ----------

const topBlocks = ws => (ws && ws.blocks && Array.isArray(ws.blocks.blocks) ? ws.blocks.blocks : []);
const inBlock = inp => inp ? (inp.block || inp.shadow || null) : null;

function exprOf(b) {
  if (!b) return 0;
  const f = b.fields || {}, A = () => exprOf(inBlock((b.inputs || {}).A)), B = () => exprOf(inBlock((b.inputs || {}).B));
  switch (b.type) {
    case 'bfx_num': return Number(f.N) || 0;
    case 'bfx_get': return String(f.NAME ?? '');
    case 'bfx_compare': return [f.OP, A(), B()];
    case 'bfx_logic':
    case 'bfx_math': {
      const op = f.OP, out = [op];
      for (const x of [A(), B()]) if (FLAT.has(op) && Array.isArray(x) && x[0] === op) out.push(...x.slice(1)); else out.push(x);
      return out;
    }
    case 'bfx_not': return ['not', A()];
    case 'bfx_random': return ['random', A(), B()];
    case 'bfx_raw_value': try { return JSON.parse(f.JSON); } catch (e) { return String(f.JSON); }
  }
  return 0;
}

function listOf(first) {
  const out = [];
  for (let b = first; b; b = b.next ? b.next.block : null) { const s = stmtOf(b); if (s !== undefined) out.push(s); }
  return out;
}
const listIn = inp => listOf(inBlock(inp));

function stmtOf(b) {
  const f = b.fields || {}, inp = b.inputs || {};
  const opt = (o, k, v) => { if (v !== undefined && v !== '') o[k] = v; };
  const sound = s => { const o = { sound: s }; opt(o, 'gain', textNum(f.GAIN)); if (f.LOOP) o.loop = true; opt(o, 'channel', f.CHANNEL); if (f.WAIT) o.wait = true; return o; };
  switch (b.type) {
    case 'bfx_sound': return sound(String(f.FILE ?? ''));
    case 'bfx_sound_any': return sound(String(f.FILES ?? '').split(',').map(x => x.trim()).filter(Boolean));
    case 'bfx_light': {
      const o = { light: String(f.EFFECT) };
      opt(o, 'color', f.COLOR); opt(o, 'leds', f.LEDS);
      opt(o, 'ms', textNum(f.MS)); opt(o, 'period_ms', textNum(f.PERIOD)); opt(o, 'for_ms', textNum(f.FOR));
      opt(o, 'color2', f.COLOR2); opt(o, 'layer', f.LAYER); opt(o, 'value', f.VALUE);
      return o;
    }
    case 'bfx_stop': return { stop: String(f.TARGET ?? 'all') };
    case 'bfx_wait': return { wait: exprOf(inBlock(inp.MS)) };
    case 'bfx_wait_for': { const o = { wait_for: String(f.EVENT) }; opt(o, 'ms', textNum(f.MS)); return o; }
    case 'bfx_wait_until': { const o = { wait_until: exprOf(inBlock(inp.COND)) }; opt(o, 'ms', textNum(f.MS)); return o; }
    case 'bfx_set': return { set: String(f.VAR), to: exprOf(inBlock(inp.TO)) };
    case 'bfx_change': { const o = { change: String(f.VAR), by: exprOf(inBlock(inp.BY)) }; if (f.WRAP) o.wrap = true; return o; }
    case 'bfx_if': return { if: exprOf(inBlock(inp.COND)), then: listIn(inp.THEN) };
    case 'bfx_ifelse': return { if: exprOf(inBlock(inp.COND)), then: listIn(inp.THEN), else: listIn(inp.ELSE) };
    case 'bfx_repeat': return { repeat: exprOf(inBlock(inp.N)), do: listIn(inp.DO) };
    case 'bfx_repeat_while': return { repeat_while: exprOf(inBlock(inp.COND)), do: listIn(inp.DO) };
    case 'bfx_together': {
      const n = Math.max(1, Math.min(6, +(b.extraState && b.extraState.branches) || +f.N || 2));
      const o = { together: Array.from({ length: n }, (_, i) => listIn(inp['B' + i])) };
      if (f.UNTIL === 'any') o.until = 'any';
      return o;
    }
    case 'bfx_goto': return { goto: String(f.PAGE ?? '') };
    case 'bfx_start': { const o = { start: String(f.PAGE ?? '') }; if (f.RESTART) o.restart = true; return o; }
    case 'bfx_end': return { end: true };
    case 'bfx_power_off': return { power: 'off' };
    case 'bfx_raw': try { return JSON.parse(f.JSON); } catch (e) { return { _unreadable: String(f.JSON) }; }
  }
  return undefined;
}

function startOf(b) {
  const f = b.fields || {};
  if (b.type === 'bfx_raw_start') { try { return JSON.parse(f.JSON); } catch (e) { return { _unreadable: String(f.JSON) }; } }
  const o = { on: String(f.EVENT ?? '') };
  const t = textNum(f.TIME);
  if (t !== undefined) { if (/\.held$/.test(o.on)) o.ms = t; else if (o.on === 'idle') o.s = t; }
  const c = inBlock((b.inputs || {}).COND);
  if (c) o.if = exprOf(c);
  o.page = String(f.PAGE ?? '');
  if (f.RESTART) o.restart = true;
  return o;
}

function compile(doc) {
  const P = clone(doc.settings || {});
  P.format = P.format || 'blaster-fx-profile/2';
  // Start blocks run in their order on the Main page: top to bottom, then left to right.
  const starts = topBlocks(doc.main).filter(b => b.type === 'bfx_when' || b.type === 'bfx_raw_start')
    .map((b, i) => ({ b, i })).sort((p, q) => ((p.b.y || 0) - (q.b.y || 0)) || ((p.b.x || 0) - (q.b.x || 0)) || (p.i - q.i)).map(p => startOf(p.b));
  P.main = { ...clone(doc.mainExtra || {}), idle: doc.idle || '', starts };
  P.pages = {};
  for (const name of doc.order || []) {
    const top = topBlocks((doc.pages || {})[name]).find(b => b.type === 'bfx_page');
    if (!top) { P.pages[name] = {}; continue; }
    const f = top.fields || {}, es = top.extraState || {}, inp = top.inputs || {};
    const pg = {};
    if (es.kind !== false) pg.kind = f.KIND === 'background' ? 'background' : 'state';
    if (es.priority !== false) pg.priority = +f.PRIORITY || 1;
    if (es.extra) Object.assign(pg, clone(es.extra));
    pg.do = listIn(inp.DO);
    const st = listIn(inp.STOPPED);
    if (st.length || es.stopped) pg.stopped = st;
    P.pages[name] = pg;
  }
  return P;
}

// ---------- block paths: where a running page is, as the engine says it ----------
// The engine names a thread's block by its place in the compiled JSON (engine.h ThreadView::path): "do.3" is the 4th
// block of the page's "do", "do.3.then.0" the first block inside it, "do.3.else.1", "do.2.do.0" (inside a repeat), and
// "do.4.together.1.0" the first block of a together's second branch. These map those paths to Blockly block ids and
// back, for a canvas's save JSON (ids included), the way compile() reads it.
function pathIds(pageWs) {
  const out = {};
  const visit = (first, prefix) => {
    let i = 0;
    for (let b = first; b; b = b.next ? b.next.block : null) {
      if (stmtOf(b) === undefined) continue;
      const p = prefix + '.' + i++, inp = b.inputs || {};
      if (b.id) out[p] = b.id;
      if (b.type === 'bfx_if' || b.type === 'bfx_ifelse') { visit(inBlock(inp.THEN), p + '.then'); visit(inBlock(inp.ELSE), p + '.else'); }
      else if (b.type === 'bfx_repeat' || b.type === 'bfx_repeat_while') visit(inBlock(inp.DO), p + '.do');
      else if (b.type === 'bfx_together') for (let k = 0; k < 6; k++) visit(inBlock(inp['B' + k]), p + '.together.' + k);
    }
  };
  const top = topBlocks(pageWs).find(b => b.type === 'bfx_page');
  if (top) { visit(inBlock((top.inputs || {}).DO), 'do'); visit(inBlock((top.inputs || {}).STOPPED), 'stopped'); }
  return out;
}
// The Main page's start blocks' ids, in the order compile() writes main.starts (the engine's start index).
function startIds(mainWs) {
  return topBlocks(mainWs).filter(b => b.type === 'bfx_when' || b.type === 'bfx_raw_start')
    .map((b, i) => ({ b, i })).sort((p, q) => ((p.b.y || 0) - (q.b.y || 0)) || ((p.b.x || 0) - (q.b.x || 0)) || (p.i - q.i)).map(p => p.b.id);
}
// A path's block id, or the nearest enclosing block's when the path goes deeper than the canvas (an edit since).
function idAt(map, path) {
  for (let p = String(path || ''); p; p = p.replace(/\.[^.]*$/, '')) { if (map[p]) return map[p]; if (!p.includes('.')) break; }
  return null;
}
// What a thread waits on, in words, for the label by its block.
function waitText(th) {
  switch (th.wait) {
    case 'time': return th.left != null ? `waiting ${th.left} ms` : 'waiting';
    case 'sound': return 'waiting for sound';
    case 'event': return `waiting for ${th.event || 'an event'}${th.left != null ? ` (${th.left} ms)` : ''}`;
    case 'until': return `waiting until${th.left != null ? ` (${th.left} ms)` : ''}`;
    case 'together': return 'waiting for its branches';
    default: return 'running';
  }
}

// A trace record in words, for the event timeline.
function recText(r) {
  const t = r.t != null ? (r.t / 1000).toFixed(2) + ' ' : '';
  switch (r.k) {
    case 'event': return t + r.name;
    case 'start': return t + `start block ${r.i + 1} → ${r.page}${r.ok ? '' : ' refused (priority)'}`;
    case 'page': return t + `${r.page} ${r.what === 'refused' ? 'refused: a page of higher priority runs' : r.what === 'no room' ? 'not started: 8 pages run' : r.what}`;
    case 'sound': return t + `sound ${r.file}${r.id ? '' : ' (not played)'}`;
    case 'done': return t + `sound ${r.id} ended`;
    case 'var': return t + `${r.name} = ${r.v}`;
    case 'drop': return t + `(${r.n} records dropped)`;
  }
  return t + JSON.stringify(r);
}
const RUN_COLOURS = ['#ffd400', '#38bdf8', '#f472b6', '#a3e635', '#fb923c', '#c084fc', '#2dd4bf', '#f87171'];
const RUN_CLS = RUN_COLOURS.map((_, i) => 'bfx-run-' + i);
function injectStyle() {
  if (typeof document === 'undefined' || document.getElementById('bfx-run-style')) return;
  const st = document.createElement('style');
  st.id = 'bfx-run-style';
  st.textContent = RUN_COLOURS.map((c, i) => `.bfx-run-${i}>.blocklyPath{stroke:${c}!important;stroke-width:4px!important}`).join('') +
    '.bfx-fired>.blocklyPath{stroke:#3ddc84!important;stroke-width:6px!important}.bfx-refused>.blocklyPath{stroke:#ff4d4d!important;stroke-width:6px!important}' +
    '.bfx-labels{position:absolute;inset:0;pointer-events:none;overflow:hidden;z-index:5}' +
    '.bfx-lbl{position:absolute;font:11px/1.4 system-ui,sans-serif;padding:1px 6px;border-radius:4px;background:#000c;color:#fff;border-left:4px solid #ffd400;white-space:nowrap}' +
    '.bfx-watch{display:flex;flex-wrap:wrap;gap:6px 14px;align-items:flex-start;padding:5px 12px;font-size:12px;border-bottom:1px solid #2a3340}' +
    '.bfx-watch[hidden]{display:none}.bfx-wl{display:flex;flex-direction:column;gap:4px;min-width:140px}' +
    '.bfx-leds{display:flex;flex-wrap:wrap;gap:2px;max-width:340px}.bfx-leds span{width:10px;height:10px;border-radius:2px;border:1px solid #0008}' +
    '.bfx-vars,.bfx-threads{display:flex;flex-wrap:wrap;gap:4px;align-items:center}.bfx-threads{flex:1 1 220px}' +
    '.bfx-chip{font-size:12px;padding:1px 7px;border-radius:10px;border:1px solid #3a4656;background:#1b222c;color:inherit;cursor:pointer;min-height:0}' +
    '.bfx-chip i{display:inline-block;width:9px;height:9px;border-radius:50%;margin-right:5px}.bfx-muted{color:#8b97a6}' +
    '.bfx-tl{flex:1 1 260px;max-height:6.6em;overflow:auto;font:11px/1.35 ui-monospace,Consolas,monospace}' +
    '.bfx-rec-start{color:#3ddc84}.bfx-bad,.bfx-rec-drop{color:#ff6b6b}.bfx-rec-var{color:#c4b5fd}.bfx-rec-sound,.bfx-rec-done{color:#7dd3fc}.bfx-rec-page{color:#cbd5e1}';
  document.head.append(st);
}

// ---------- names in the doc: pages, for renaming ----------

function walkJsonBlocks(ws, fn) {
  const visit = b => {
    if (!b) return;
    fn(b);
    for (const inp of Object.values(b.inputs || {})) { visit(inp.block); visit(inp.shadow); }
    if (b.next) visit(b.next.block);
  };
  topBlocks(ws).forEach(visit);
}
function renamePageRefs(doc, old, nu) {
  if (doc.idle === old) doc.idle = nu;
  const fix = b => {
    if (b.fields && (b.type === 'bfx_goto' || b.type === 'bfx_start' || b.type === 'bfx_when') && b.fields.PAGE === old) b.fields.PAGE = nu;
    if (b.type === 'bfx_page' && b.fields && b.fields.NAME === old) b.fields.NAME = nu;
  };
  walkJsonBlocks(doc.main, fix);
  for (const ws of Object.values(doc.pages || {})) walkJsonBlocks(ws, fix);
}

// A motion, variable, LED group or sound file renamed outside the blocks: the blocks that name it follow. kind:
// 'motion', 'var', 'group' or 'sound'. Blocks written as JSON (bfx_raw) are left as they are.
function renameInDoc(doc, kind, old, nu) {
  const fix = b => {
    const f = b.fields;
    if (!f) return;
    if (kind === 'motion' && (b.type === 'bfx_when' || b.type === 'bfx_wait_for')) {
      if (f.EVENT === 'motion.' + old) f.EVENT = 'motion.' + nu;
      else if (f.EVENT === 'motion.' + old + '.end') f.EVENT = 'motion.' + nu + '.end';
    }
    if (kind === 'var') {
      if ((b.type === 'bfx_set' || b.type === 'bfx_change') && f.VAR === old) f.VAR = nu;
      if (b.type === 'bfx_get' && typeof f.NAME === 'string') {
        if (f.NAME === old) f.NAME = nu;
        else if (f.NAME === old + '.min' || f.NAME === old + '.max') f.NAME = nu + f.NAME.slice(old.length);
      }
      if (b.type === 'bfx_light' && f.VALUE === old) f.VALUE = nu;
    }
    if (kind === 'group' && b.type === 'bfx_light' && typeof f.LEDS === 'string')
      f.LEDS = f.LEDS.split(',').map(x => (x.trim() === old ? nu : x.trim())).join(',');
    if (kind === 'sound') {  // file names: any case
      const is = x => String(x).trim().toLowerCase() === String(old).toLowerCase();
      if (b.type === 'bfx_sound' && is(f.FILE)) f.FILE = nu;
      if (b.type === 'bfx_sound_any' && typeof f.FILES === 'string') f.FILES = f.FILES.split(',').map(x => (is(x) ? nu : x.trim())).join(', ');
    }
  };
  walkJsonBlocks(doc.main, fix);
  for (const ws of Object.values(doc.pages || {})) walkJsonBlocks(ws, fix);
}
// The same on a profile, with no editor open.
function renameInProfile(P, kind, old, nu) { const d = decompile(P); renameInDoc(d, kind, old, nu); return compile(d); }

// A new, empty page's canvas.
function pageCanvas(name, kind, priority) {
  return { blocks: { languageVersion: 0, blocks: [{ type: 'bfx_page', x: 20, y: 20, deletable: false,
    fields: { NAME: name, KIND: kind || 'state', PRIORITY: String(priority || 1) }, extraState: { kind: true, priority: true, stopped: false } }] } };
}

// ---------- the block definitions (browser) ----------

// What the drop-downs offer. The editor fills it from the profile.
const ctx = { sounds: [], vars: [], pages: [], motions: {}, buttons: ['Trigger', 'Side'], narrow: false };

const COLOURS = { event: 45, sound: 290, light: 60, wait: 200, vars: 330, control: 120, pages: 20, value: 230, raw: 0 };

function eventOptions(forWait) {
  const out = [];
  const bt = (id, label) => {
    for (const [e, txt] of [['press', 'is pressed'], ['release', 'is released'], ['click', 'is clicked'], ['double', 'is double-clicked'], ['held', 'is held']])
      if (!(forWait && e === 'held')) out.push([`${label} ${txt}`, `${id}.${e}`]);
  };
  bt('trigger', ctx.buttons[0] || 'Trigger'); bt('side', ctx.buttons[1] || 'Side');
  for (const [n, type] of Object.entries(ctx.motions)) {
    out.push([`motion ${n}`, `motion.${n}`]);
    if (type === 'tilt') out.push([`motion ${n} ends`, `motion.${n}.end`]);
  }
  if (!forWait) out.push(['no input for (s)', 'idle'], ['turned on', 'boot'], ['turning off', 'shutdown']);
  out.push(['battery low', 'battery.low'], ['USB plugged in', 'usb.in'], ['USB unplugged', 'usb.out']);
  if (!forWait) out.push(['a condition becomes true', 'becomes']);
  return out;
}
function valueOptions() {
  const out = [];
  for (const v of ctx.vars) out.push([v, v]);
  for (const v of ctx.vars) out.push([`${v} max`, `${v}.max`], [`${v} min`, `${v}.min`]);
  const b0 = ctx.buttons[0] || 'Trigger', b1 = ctx.buttons[1] || 'Side';
  out.push([`${b0} is down`, 'trigger.down'], [`${b1} is down`, 'side.down'], [`${b0} held ms`, 'trigger.held_ms'], [`${b1} held ms`, 'side.held_ms'],
    ['page ms', 'page_ms'], ['pitch °', 'pitch'], ['roll °', 'roll'], ['battery %', 'battery'], ['USB in', 'usb']);
  return out;
}

function define(Blockly) {
  if (define.done) return;
  define.done = true;

  // A drop-down whose list comes from the profile. It keeps any value it is given, so loading never loses a name the
  // list does not have yet (a page or sound that is missing shows as it is, and the engine says what is wrong).
  class Dyn extends Blockly.FieldDropdown {
    constructor(gen) {
      super(function () {
        const list = gen().map(o => [String(o[0]), String(o[1])]);
        const v = this.getValue && this.getValue();
        if (v != null && v !== '' && !list.some(o => o[1] === v)) list.unshift([v, v]);
        if (!list.length) list.push(['(none)', '']);
        return list;
      });
    }
    doClassValidation_(v) { return v == null ? null : String(v); }
  }
  // Text that may be left blank (blank: the setting is left out, so the engine's default applies). Numbers get the
  // number keyboard on a phone.
  class Opt extends Blockly.FieldTextInput {
    constructor(value, numeric) { super(value ?? ''); this.numeric = numeric; }
    doClassValidation_(v) {
      v = v == null ? '' : String(v);
      if (this.numeric && v.trim() !== '' && !Number.isFinite(Number(v))) return null;
      return v;
    }
    widgetCreate_() { const el = super.widgetCreate_(); if (this.numeric) el.inputMode = 'decimal'; return el; }
    getText_() { const v = this.getValue(); return v === '' ? '–' : null; }
  }
  // A colour: "#rrggbb", "#rgb" or blank (the effect's own colour). Shown as a swatch; a tap opens the phone's or the
  // browser's colour picker.
  class Colour extends Blockly.FieldTextInput {
    doClassValidation_(v) { v = v == null ? '' : String(v).trim(); return v === '' || /^#([0-9a-fA-F]{3}|[0-9a-fA-F]{6})$/.test(v) ? v : null; }
    getText_() { return this.getValue() ? '   ' : 'default'; }
    paint_() {
      const r = this.borderRect_; if (!r) return;
      const v = this.getValue();
      r.style.fill = v || ''; r.style.fillOpacity = v ? '1' : '';
    }
    render_() { super.render_(); this.paint_(); }
    doValueUpdate_(v) { super.doValueUpdate_(v); this.paint_(); }
    showEditor_(e) {
      const inp = document.createElement('input');
      inp.type = 'color';
      if (inp.type !== 'color') return super.showEditor_(e);
      let v = this.getValue() || '#ffffff';
      if (v.length === 4) v = '#' + v[1] + v[1] + v[2] + v[2] + v[3] + v[3];
      inp.value = v.toLowerCase();
      const x = e && e.clientX != null ? e.clientX : 40, y = e && e.clientY != null ? e.clientY : 40;
      inp.style.cssText = `position:fixed;left:${x}px;top:${y}px;width:1px;height:1px;opacity:0;border:0;padding:0`;
      document.body.append(inp);
      const done = () => { setTimeout(() => inp.remove(), 0); };
      inp.addEventListener('input', () => this.setValue(inp.value));
      inp.addEventListener('change', () => { this.setValue(inp.value); done(); });
      inp.addEventListener('blur', done);
      inp.click();
    }
  }

  const F = {
    dyn: gen => new Dyn(gen),
    sel: opts => new Blockly.FieldDropdown(opts.map(o => Array.isArray(o) ? o : [o, o])),
    opt: (num, v) => new Opt(v, num),
    text: v => new Blockly.FieldTextInput(v ?? ''),
    chk: () => new Blockly.FieldCheckbox(false),
    colour: () => new Colour(''),
  };
  const fxOptions = () => Object.keys(typeof EFFECTS === 'object' ? EFFECTS : { solid: 1, pulse: 1, chase: 1, sparkle: 1, flicker: 1, rainbow: 1, bar: 1,
    ramp: 1, flash: 1, fade: 1, muzzle: 1, sweep: 1, off: 1 }).map(k => [k, k]);
  const B = Blockly.Blocks;
  const stmt = (blk, colour, tip) => { blk.setPreviousStatement(true); blk.setNextStatement(true); blk.setColour(colour); if (tip) blk.setTooltip(tip); };
  const val = (blk, tip) => { blk.setOutput(true); blk.setColour(COLOURS.value); if (tip) blk.setTooltip(tip); };

  // ---- Main page ----
  B.bfx_when = { init() {
    this.appendDummyInput().appendField('when').appendField(F.dyn(() => eventOptions(false)), 'EVENT').appendField(F.opt(true), 'TIME');
    this.appendValueInput('COND').appendField('if');
    this.appendDummyInput().appendField('start').appendField(F.dyn(() => ctx.pages.map(p => [p, p])), 'PAGE').appendField('restart').appendField(F.chk(), 'RESTART');
    this.setColour(COLOURS.event);
    if (ctx.narrow) this.setInputsInline(false);  // on a phone: three short rows
    this.setTooltip('A start block. The number after the event: ms for "is held", seconds for "no input". The condition is optional ("becomes" needs one). Restart: may replace a page of the same priority, or start a running background page again.');
  },
  customContextMenu(options) { if (ctx.fire) options.push({ text: 'Fire this start block', enabled: true, callback: () => ctx.fire(this.id) }); } };
  B.bfx_raw_start = { init() {
    this.appendDummyInput().appendField('start block (JSON)').appendField(F.text('{}'), 'JSON');
    this.setColour(COLOURS.raw); this.setTooltip('A start block the editor cannot show as blocks, kept as written');
  } };

  // ---- A page ----
  B.bfx_page = {
    init() {
      this.appendDummyInput().appendField('page').appendField(new Blockly.FieldLabelSerializable(''), 'NAME')
        .appendField(F.sel([['state', 'state'], ['background', 'background']]), 'KIND').appendField('priority')
        .appendField(F.sel(['1', '2', '3', '4', '5']), 'PRIORITY');
      this.appendStatementInput('DO');
      this.appendStatementInput('STOPPED').appendField('when stopped');
      this.setColour(COLOURS.pages);
      this.setTooltip('A state page is what the blaster is doing; one runs at a time. A background page runs alongside. A page may interrupt a state of lower priority (or equal, with restart). "When stopped" runs at once when this page is interrupted.');
      this.es_ = { kind: true, priority: true, stopped: false };
    },
    saveExtraState() { return this.es_; },
    loadExtraState(s) { this.es_ = s || {}; },
  };

  // ---- Sound and light ----
  const soundOpts = blk => {
    blk.appendDummyInput().appendField('gain').appendField(F.opt(true), 'GAIN').appendField('loop').appendField(F.chk(), 'LOOP');
    blk.appendDummyInput().appendField('channel').appendField(F.opt(false), 'CHANNEL').appendField('wait until done').appendField(F.chk(), 'WAIT');
  };
  B.bfx_sound = { init() {
    this.appendDummyInput().appendField('play').appendField(F.dyn(() => ctx.sounds.map(s => [s, s])), 'FILE');
    soundOpts(this); stmt(this, COLOURS.sound, 'Gain 0 to 1 (blank: 1). A sound on a channel replaces the one there, but a loop of the same file keeps going.');
  } };
  B.bfx_sound_any = { init() {
    this.appendDummyInput().appendField('play one of').appendField(F.text('a.wav, b.wav'), 'FILES');
    soundOpts(this); stmt(this, COLOURS.sound, 'Picks one of the files, at random. Separate them with commas.');
  } };
  B.bfx_stop = { init() {
    this.appendDummyInput().appendField('stop sounds').appendField(F.text('all'), 'TARGET');
    stmt(this, COLOURS.sound, 'all, a channel, or a file');
  } };
  B.bfx_light = { init() {
    this.appendDummyInput().appendField('light').appendField(F.sel(fxOptions()), 'EFFECT').appendField(F.colour(), 'COLOR')
      .appendField('LEDs').appendField(F.opt(false), 'LEDS');
    this.appendDummyInput().appendField('ms').appendField(F.opt(true), 'MS').appendField('period').appendField(F.opt(true), 'PERIOD')
      .appendField('for ms').appendField(F.opt(true), 'FOR');
    this.appendDummyInput().appendField('colour 2').appendField(F.colour(), 'COLOR2').appendField('layer')
      .appendField(F.sel([['default', ''], ['base', 'base'], ['top', 'top']]), 'LAYER')
      .appendField('shows').appendField(F.dyn(() => [['default', ''], ['battery', 'battery'], ...ctx.vars.map(v => [v, v])]), 'VALUE');
    stmt(this, COLOURS.light, 'Blank settings take the effect\'s own. LEDs: all, 0-2, or a group such as muzzle. ms: the effect\'s length; for ms: it ends after that long. "shows": what a bar shows.');
  } };

  // ---- Waiting ----
  B.bfx_wait = { init() {
    this.appendValueInput('MS').appendField('wait'); this.appendDummyInput().appendField('ms'); this.setInputsInline(true);
    stmt(this, COLOURS.wait);
  } };
  B.bfx_wait_for = { init() {
    this.appendDummyInput().appendField('wait until').appendField(F.dyn(() => eventOptions(true)), 'EVENT').appendField('give up after ms')
      .appendField(F.opt(true), 'MS');
    stmt(this, COLOURS.wait, 'Waits for the event. Blank: waits as long as it takes.');
  } };
  B.bfx_wait_until = { init() {
    this.appendValueInput('COND').appendField('wait until');
    this.appendDummyInput().appendField('give up after ms').appendField(F.opt(true), 'MS');
    stmt(this, COLOURS.wait);
  } };

  // ---- Variables ----
  B.bfx_set = { init() {
    this.appendValueInput('TO').appendField('set').appendField(F.dyn(() => ctx.vars.map(v => [v, v])), 'VAR').appendField('to');
    this.setInputsInline(true); stmt(this, COLOURS.vars, 'Kept within the variable\'s min and max');
  } };
  B.bfx_change = { init() {
    this.appendValueInput('BY').appendField('change').appendField(F.dyn(() => ctx.vars.map(v => [v, v])), 'VAR').appendField('by');
    this.appendDummyInput().appendField('wrap').appendField(F.chk(), 'WRAP');
    this.setInputsInline(true); stmt(this, COLOURS.vars, 'Wrap: past max goes round to min (and below min to max), as for stepping through modes');
  } };

  // ---- Control ----
  B.bfx_if = { init() {
    this.appendValueInput('COND').appendField('if'); this.appendStatementInput('THEN').appendField('then');
    stmt(this, COLOURS.control);
  } };
  B.bfx_ifelse = { init() {
    this.appendValueInput('COND').appendField('if'); this.appendStatementInput('THEN').appendField('then'); this.appendStatementInput('ELSE').appendField('else');
    stmt(this, COLOURS.control);
  } };
  B.bfx_repeat = { init() {
    this.appendValueInput('N').appendField('repeat'); this.appendDummyInput().appendField('times'); this.setInputsInline(true);
    this.appendStatementInput('DO'); stmt(this, COLOURS.control);
  } };
  B.bfx_repeat_while = { init() {
    this.appendValueInput('COND').appendField('repeat while'); this.appendStatementInput('DO'); stmt(this, COLOURS.control);
  } };
  B.bfx_together = {
    init() {
      this.n_ = 0;
      const field = F.sel(['1', '2', '3', '4', '5', '6']);
      field.setValidator(v => { this.shape_(+v); return v; });
      this.appendDummyInput('HEAD').appendField('do together').appendField(field, 'N').appendField('branches, until')
        .appendField(F.sel([['all end', 'all'], ['any ends', 'any']]), 'UNTIL');
      this.shape_(2); field.setValue('2');
      stmt(this, COLOURS.control, 'The branches run side by side. "any ends" stops the others when the first ends. Each branch is a thread; there are 8 in all.');
    },
    shape_(n) {
      n = Math.max(1, Math.min(6, n | 0));
      while (this.n_ < n) { this.appendStatementInput('B' + this.n_).appendField('branch ' + (this.n_ + 1)); this.n_++; }
      while (this.n_ > n) { this.n_--; this.removeInput('B' + this.n_); }
    },
    saveExtraState() { return { branches: this.n_ }; },
    loadExtraState(s) { this.shape_((s && s.branches) || 2); },
  };

  // ---- Pages ----
  B.bfx_goto = { init() {
    this.appendDummyInput().appendField('go to page').appendField(F.dyn(() => ctx.pages.map(p => [p, p])), 'PAGE');
    this.setPreviousStatement(true); this.setColour(COLOURS.pages); this.setTooltip('This page stops (without its "when stopped" blocks) and the other runs in its place');
  } };
  B.bfx_start = { init() {
    this.appendDummyInput().appendField('start page').appendField(F.dyn(() => ctx.pages.map(p => [p, p])), 'PAGE').appendField('restart').appendField(F.chk(), 'RESTART');
    stmt(this, COLOURS.pages, 'As a start block would, with the same priority rules');
  } };
  B.bfx_end = { init() {
    this.appendDummyInput().appendField('back to idle'); this.setPreviousStatement(true); this.setColour(COLOURS.pages);
    this.setTooltip('Ends this page. A state page hands over to the Idle page.');
  } };
  B.bfx_power_off = { init() {
    this.appendDummyInput().appendField('turn off'); this.setPreviousStatement(true); this.setColour(COLOURS.pages);
  } };
  B.bfx_raw = { init() {
    this.appendDummyInput().appendField('JSON').appendField(F.text('{}'), 'JSON'); stmt(this, COLOURS.raw, 'A block the editor cannot show, kept as written');
  } };

  // ---- Values ----
  B.bfx_num = { init() { this.appendDummyInput().appendField(new Blockly.FieldNumber(0), 'N'); val(this); } };
  B.bfx_get = { init() { this.appendDummyInput().appendField(F.dyn(valueOptions), 'NAME'); val(this, 'A variable or a reading'); } };
  B.bfx_compare = { init() {
    this.appendValueInput('A'); this.appendValueInput('B').appendField(F.sel(CMP), 'OP'); this.setInputsInline(true); val(this);
  } };
  B.bfx_logic = { init() {
    this.appendValueInput('A'); this.appendValueInput('B').appendField(F.sel(LOGIC), 'OP'); this.setInputsInline(true); val(this);
  } };
  B.bfx_math = { init() {
    this.appendValueInput('A'); this.appendValueInput('B').appendField(F.sel(MATH), 'OP'); this.setInputsInline(true); val(this);
  } };
  B.bfx_not = { init() { this.appendValueInput('A').appendField('not'); this.setInputsInline(true); val(this); } };
  B.bfx_random = { init() {
    this.appendValueInput('A').appendField('random'); this.appendValueInput('B').appendField('to'); this.setInputsInline(true); val(this, 'A whole number from one to the other');
  } };
  B.bfx_raw_value = { init() { this.appendDummyInput().appendField('JSON').appendField(F.text('0'), 'JSON'); this.setOutput(true); this.setColour(COLOURS.raw); } };
}

// ---------- toolboxes ----------

const num = n => ({ shadow: { type: 'bfx_num', fields: { N: n } } });
function pageToolbox() {
  return { kind: 'categoryToolbox', contents: [
    { kind: 'category', name: 'Sound', colour: COLOURS.sound, contents: [
      { kind: 'block', type: 'bfx_sound' }, { kind: 'block', type: 'bfx_sound_any' }, { kind: 'block', type: 'bfx_stop' }] },
    { kind: 'category', name: 'Light', colour: COLOURS.light, contents: [
      { kind: 'block', type: 'bfx_light', fields: { EFFECT: 'flash', COLOR: '#ffffff' } },
      { kind: 'block', type: 'bfx_light', fields: { EFFECT: 'pulse', COLOR: '#0040ff' } },
      { kind: 'block', type: 'bfx_light', fields: { EFFECT: 'off' } }] },
    { kind: 'category', name: 'Wait', colour: COLOURS.wait, contents: [
      { kind: 'block', type: 'bfx_wait', inputs: { MS: num(200) } }, { kind: 'block', type: 'bfx_wait_for', fields: { EVENT: 'trigger.release' } },
      { kind: 'block', type: 'bfx_wait_until' }] },
    { kind: 'category', name: 'Variables', colour: COLOURS.vars, contents: [
      { kind: 'block', type: 'bfx_set', inputs: { TO: num(0) } }, { kind: 'block', type: 'bfx_change', inputs: { BY: num(1) } }] },
    { kind: 'category', name: 'Control', colour: COLOURS.control, contents: [
      { kind: 'block', type: 'bfx_if' }, { kind: 'block', type: 'bfx_ifelse' }, { kind: 'block', type: 'bfx_repeat', inputs: { N: num(3) } },
      { kind: 'block', type: 'bfx_repeat_while' }, { kind: 'block', type: 'bfx_together' }] },
    { kind: 'category', name: 'Pages', colour: COLOURS.pages, contents: [
      { kind: 'block', type: 'bfx_goto' }, { kind: 'block', type: 'bfx_start' }, { kind: 'block', type: 'bfx_end' }, { kind: 'block', type: 'bfx_power_off' }] },
    valuesCategory(),
  ] };
}
function valuesCategory() {
  return { kind: 'category', name: 'Values', colour: COLOURS.value, contents: [
    { kind: 'block', type: 'bfx_num' }, { kind: 'block', type: 'bfx_get' },
    { kind: 'block', type: 'bfx_compare', fields: { OP: '>' }, inputs: { A: { block: { type: 'bfx_get' } }, B: num(0) } },
    { kind: 'block', type: 'bfx_logic' }, { kind: 'block', type: 'bfx_not' },
    { kind: 'block', type: 'bfx_math', inputs: { A: num(1), B: num(1) } }, { kind: 'block', type: 'bfx_random', inputs: { A: num(1), B: num(6) } }] };
}
function mainToolbox() {
  return { kind: 'categoryToolbox', contents: [
    { kind: 'category', name: 'Start', colour: COLOURS.event, contents: [
      { kind: 'block', type: 'bfx_when', fields: { EVENT: 'trigger.press' } },
      { kind: 'block', type: 'bfx_when', fields: { EVENT: 'side.click' } },
      { kind: 'block', type: 'bfx_when', fields: { EVENT: 'side.held', TIME: '800' } },
      { kind: 'block', type: 'bfx_when', fields: { EVENT: 'boot' } },
      { kind: 'block', type: 'bfx_when', fields: { EVENT: 'idle', TIME: '30' } },
      { kind: 'block', type: 'bfx_when', fields: { EVENT: 'becomes' } }] },
    valuesCategory(),
  ] };
}

// ---------- the editor ----------
//
// opts: { phone: bool, onChange(profile), onStartPage(name) (optional: a ▶ button that starts the page in a simulator),
//         storeKey (optional: localStorage key prefix that keeps Blockly's layout per profile name) }

// Dark, like both pages.
function darkTheme(Blockly) {
  if (!darkTheme.t) darkTheme.t = Blockly.Theme.defineTheme('bfx-dark', {
    base: Blockly.Themes.Classic,
    componentStyles: {
      workspaceBackgroundColour: '#14181e', toolboxBackgroundColour: '#181d24', toolboxForegroundColour: '#d9dfe7',
      flyoutBackgroundColour: '#1f252e', flyoutForegroundColour: '#d9dfe7', flyoutOpacity: 0.95, scrollbarColour: '#4a5563',
      scrollbarOpacity: 0.6, insertionMarkerColour: '#ffffff', insertionMarkerOpacity: 0.3, cursorColour: '#d0d0d0',
    },
  });
  return darkTheme.t;
}

class Editor {
  constructor(host, opts = {}) {
    this.opts = opts;
    this.host = host;
    this.cur = null;  // '' for the Main page, or a page name
    const el = (tag, props = {}, ...kids) => { const e = document.createElement(tag); Object.assign(e, props); e.append(...kids); return e; };
    this.el = el;
    this.bar = el('div', { className: 'bfx-bar' });
    this.watchEl = el('div', { className: 'bfx-watch', hidden: true });
    this.canvas = el('div', { className: 'bfx-canvas' });
    this.canvas.style.position = 'relative';
    this.labels = el('div', { className: 'bfx-labels' });
    host.replaceChildren(this.bar, this.watchEl, this.canvas);
    this.live = false;       // Live: the host sends each edit to the board
    this.watchSrc = '';      // '', 'sim' or 'board': whose trace the canvas shows
    this.W = { snap: null, recs: [], marks: new Map(), maps: null };
    injectStyle();
    if (typeof Blockly === 'undefined') { this.canvas.textContent = 'The block editor (web/vendor/blockly) did not load.'; return; }
    ctx.narrow = !!opts.phone;
    define(Blockly);
    this.ws = Blockly.inject(this.canvas, {
      toolbox: mainToolbox(), trashcan: true, sounds: false, renderer: opts.phone ? 'zelos' : 'geras',
      zoom: { controls: true, wheel: !opts.phone, startScale: opts.phone ? 0.7 : 0.85, maxScale: 2, minScale: 0.3, pinch: true },
      move: { scrollbars: true, drag: true, wheel: true }, grid: { spacing: 24, length: 2, colour: '#2a3340', snap: false },
      theme: darkTheme(Blockly),
    });
    this.canvas.append(this.labels);
    ctx.fire = id => this.fire(id);
    this.ws.addChangeListener(e => {
      if (e.isUiEvent) { if (e.type === Blockly.Events.VIEWPORT_CHANGE || e.type === Blockly.Events.SELECTED) this.placeLabels(); return; }
      this.W.maps = null;   // block paths change with any edit
      if (this.loading) return;
      this.dirty = true;
      clearTimeout(this.t);
      this.t = setTimeout(() => this.emit(), 250);
    });
  }

  // Opens a profile. A layout kept in this browser is used if it still compiles to the same profile.
  load(profile) {
    this.doc = decompile(profile);
    const kept = this.kept(profile);
    if (kept) this.doc = kept;
    this.syncCtx();
    const want = this.cur !== null && (this.cur === '' || this.doc.order.includes(this.cur)) ? this.cur : '';
    this.cur = null;  // the canvas holds the old profile: not saved into the new one
    this.show(want, !kept);
  }
  kept(profile) {
    if (!this.opts.storeKey) return null;
    try {
      const d = JSON.parse(localStorage.getItem(this.opts.storeKey + ':' + (profile.name || '')) || 'null');
      if (d && same(compile(d), profile)) return d;
    } catch (e) { /* none */ }
    return null;
  }
  keep() {
    if (!this.opts.storeKey || !this.doc) return;
    try { localStorage.setItem(this.opts.storeKey + ':' + ((this.doc.settings || {}).name || ''), JSON.stringify({ ...this.doc, layout: false })); } catch (e) { /* full */ }
  }
  syncCtx() {
    const s = this.doc.settings || {};
    ctx.vars = Object.keys(isObj(s.vars) ? s.vars : {});
    ctx.pages = [...this.doc.order];
    ctx.motions = Object.fromEntries(Object.entries(isObj(s.motions) ? s.motions : {}).map(([n, d]) => [n, isObj(d) ? d.type : '']));
    ctx.buttons = [(s.buttons || {}).trigger || 'Trigger', (s.buttons || {}).side || 'Side'];
    const snd = new Set([...(this.opts.sounds ? this.opts.sounds() : []), ...(this.doc.sounds || [])]);
    ctx.sounds = [...snd].sort();
  }
  save() { if (this.ws && this.cur !== null) { const j = Blockly.serialization.workspaces.save(this.ws); if (this.cur === '') this.doc.main = j; else this.doc.pages[this.cur] = j; } }
  emit() {
    this.save(); this.keep(); this.dirty = false;
    if (this.opts.onChange) this.opts.onChange(this.profile());
  }
  profile() { this.save(); return compile(this.doc); }
  // Settings (name, vars, motions ...) changed outside the blocks.
  setSettings(settings) { this.doc.settings = clone(settings); this.syncCtx(); this.keep(); }
  // A motion, variable or LED group renamed outside the blocks (see renameInDoc). settings: the profile's new settings.
  // The layout is kept.
  rename(kind, old, nu, settings) {
    const name = this.cur;
    this.save();
    renameInDoc(this.doc, kind, old, nu);
    if (settings) this.doc.settings = clone(settings);
    this.syncCtx(); this.keep();
    if (name !== null) { this.cur = null; this.show(name); }
  }

  show(name, layout) {
    if (!this.ws) return;
    this.save();
    // Hidden (another tab is showing): Blockly cannot lay out blocks it cannot measure. refresh() shows it later.
    if (!this.canvas.offsetParent) { this.cur = null; this.pending = { name, layout: layout || (this.pending && this.pending.layout) }; return; }
    this.pending = null;
    this.cur = name;
    this.loading = true;
    Blockly.Events.disable();  // loading a canvas is not an edit
    try {
      this.ws.updateToolbox(name === '' ? mainToolbox() : pageToolbox());
      this.ws.clear();
      Blockly.serialization.workspaces.load((name === '' ? this.doc.main : this.doc.pages[name]) || {}, this.ws);
      if (name !== '') { const top = this.ws.getTopBlocks(false).find(b => b.type === 'bfx_page'); if (top) top.setFieldValue(name, 'NAME'); }
      if (layout || this.doc.layout) this.ws.cleanUp();
    } finally { Blockly.Events.enable(); }
    Blockly.svgResize(this.ws);
    this.toTopLeft();
    this.loading = false;
    this.W.maps = null; this.W.marks = new Map();
    this.renderBar();
    this.drawMarks();
    setTimeout(() => { Blockly.svgResize(this.ws); }, 0);
  }
  resize() { if (this.ws) Blockly.svgResize(this.ws); }
  // The blocks' top left corner at the canvas's top left, so a page starts where it is read from.
  toTopLeft() {
    try {
      const c = this.ws.getMetricsManager().getContentMetrics();
      this.ws.scroll(-c.left + 12, -c.top + 12);
    } catch (e) { this.ws.scrollCenter(); }
  }
  // Call when the editor's host becomes visible again.
  refresh() { if (this.pending) { const p = this.pending; this.show(p.name, p.layout); } else if (this.cur === null && this.doc) this.show(''); else this.resize(); }

  renderBar() {
    const el = this.el, d = this.doc;
    const pick = el('select', { className: 'bfx-pick', title: 'The Main page, or a page' });
    pick.append(el('option', { value: '\u0000', textContent: 'Main: start blocks' }));
    for (const n of d.order) pick.append(el('option', { value: n, textContent: n + (n === d.idle ? '  (idle)' : '') }));
    pick.value = this.cur === '' ? '\u0000' : this.cur;
    pick.onchange = () => this.show(pick.value === '\u0000' ? '' : pick.value);
    const btn = (txt, title, fn) => el('button', { type: 'button', textContent: txt, title, onclick: fn });
    const kids = [pick, btn('+ Page', 'Add a page', () => this.addPage())];
    if (this.cur === '') {
      const idle = el('select', { title: 'The state page the blaster goes back to' });
      for (const n of d.order) idle.append(el('option', { value: n, textContent: n }));
      if (!d.order.includes(d.idle)) idle.prepend(el('option', { value: d.idle, textContent: d.idle || '(none)' }));
      idle.value = d.idle;
      idle.onchange = () => { d.idle = idle.value; this.renderBar(); this.emit(); };
      kids.push(el('label', { className: 'bfx-idle' }, 'Idle page ', idle));
      if (this.opts.onFire) kids.push(btn('Fire', 'Fire the selected start block, as if its event happened (also: right-click a start block)', () => {
        const sel = Blockly.getSelected ? Blockly.getSelected() : Blockly.common && Blockly.common.getSelected();
        if (sel && sel.type === 'bfx_when') this.fire(sel.id); else this.note('Select a start block first');
      }));
    } else {
      kids.push(btn('Rename', 'Rename this page', () => this.renamePage()), btn('Delete', 'Delete this page', () => this.deletePage()));
      if (this.opts.onStartPage) kids.push(btn('▶', 'Start this page in the simulator', () => this.opts.onStartPage(this.cur)));
      if (this.opts.onRunOnBoard && this.board()) kids.push(btn('▶ Run on board', 'Start this page on the board, whatever its priority', () => this.opts.onRunOnBoard(this.cur)));
    }
    if (this.opts.onStopAll) kids.push(btn('■ Stop all', 'Stop every page and sound (in the simulator, or on the board when watching it)', () => this.opts.onStopAll(this.watchSrc)));
    if (this.opts.onWatch) {
      const w = el('select', { className: 'bfx-watchpick', title: 'Show the running blocks, variables, events and LEDs of the simulator or the board' });
      w.append(el('option', { value: '', textContent: 'Watch: off' }));
      if (this.opts.sim !== false) w.append(el('option', { value: 'sim', textContent: 'Watch: simulator' }));
      if (this.board()) w.append(el('option', { value: 'board', textContent: 'Watch: board' }));
      if (this.watchSrc === 'board' && !this.board()) this.watchSrc = '';
      w.value = this.watchSrc;
      w.onchange = () => this.setWatch(w.value);
      kids.push(w);
    }
    if (this.opts.onLive && this.board()) {
      const live = el('input', { type: 'checkbox', checked: this.live });
      live.onchange = () => { this.live = live.checked; this.opts.onLive(this.live); };
      kids.push(el('label', { className: 'bfx-idle bfx-live', title: 'Send each edit to the board (profile.json only, about a second after you stop). The board reloads it and keeps going. Sounds still go with Send' }, live, 'Live'));
    }
    this.bar.replaceChildren(...kids);
  }
  board() { return !!(this.opts.board && this.opts.board()); }
  // The board connected or went: the bar shows or hides what needs it.
  boardChanged() {
    if (!this.board()) { if (this.watchSrc === 'board') this.setWatch(''); if (this.live) { this.live = false; if (this.opts.onLive) this.opts.onLive(false); } }
    if (this.ws && this.doc) this.renderBar();
  }
  note(msg) { (this.opts.toast || (m => console.log(m)))(msg); }
  // Start block by id: the host fires it (simulator or board) by its place in main.starts.
  fire(id) {
    if (!this.opts.onFire || this.cur !== '') return;
    this.save();
    const ids = startIds(this.doc.main), i = ids.indexOf(id);
    if (i < 0) return this.note('That is not a start block on the Main page');
    const b = topBlocks(this.doc.main).find(x => x.id === id);
    this.opts.onFire(i, b ? startOf(b) : null, this.watchSrc);
  }

  // ---------- watching: the running blocks, variables, events and LEDs ----------
  setWatch(src) {
    if (src === this.watchSrc) return;
    this.watchSrc = src;
    this.W.snap = null; this.W.recs = []; this.W.drop = null;
    this.watchEl.hidden = !src;
    this.drawMarks(); this.drawWatch();
    if (this.opts.onWatch) this.opts.onWatch(src);
    if (this.bar.querySelector('.bfx-watchpick')) this.bar.querySelector('.bfx-watchpick').value = src;
    this.resize();
  }
  // A trace from the host: {src, t, rec: [records], drop, snap} (snap null or absent: unchanged), as the board's
  // trace events and the simulator's bfx_trace give it.
  watch(tr) {
    if (!tr || tr.src !== this.watchSrc) return;
    if (tr.snap) this.W.snap = tr.snap;
    const recs = Array.isArray(tr.rec) ? tr.rec : [];
    for (const r of recs) {
      this.W.recs.push(r);
      if (r.k === 'start') this.flashStart(r.i, r.ok);
    }
    // drop counts up from when the trace started: a record for each rise. The first trace sets where it starts.
    const drop = +tr.drop || 0, rise = this.W.drop == null ? 0 : drop - this.W.drop;
    this.W.drop = drop;
    if (rise > 0) this.W.recs.push({ k: 'drop', t: tr.t, n: rise });
    if (this.W.recs.length > 60) this.W.recs.splice(0, this.W.recs.length - 60);
    if (tr.snap || recs.length || rise > 0) { this.drawMarks(); this.drawWatch(); }
  }
  maps() {
    if (!this.W.maps && this.ws && this.cur !== null) {
      const j = Blockly.serialization.workspaces.save(this.ws);
      this.W.maps = this.cur === '' ? { starts: startIds(j) } : { paths: pathIds(j) };
    }
    return this.W.maps || {};
  }
  flashStart(i, ok) {
    if (this.cur !== '' || !this.ws) return;
    const id = (this.maps().starts || [])[i], b = id && this.ws.getBlockById(id);
    if (!b) return;
    const g = b.getSvgRoot(), cls = ok ? 'bfx-fired' : 'bfx-refused';
    g.classList.remove('bfx-fired', 'bfx-refused'); g.classList.add(cls);
    clearTimeout(b.bfxFlashT); b.bfxFlashT = setTimeout(() => g.classList.remove(cls), 700);
  }
  // The running threads' blocks on this canvas: an outline in the thread's colour and a label.
  drawMarks() {
    const want = new Map();
    const snap = this.watchSrc ? this.W.snap : null;
    if (snap && this.ws && this.cur) {
      const paths = this.maps().paths || {};
      for (const th of snap.threads || []) {
        if (th.page !== this.cur) continue;
        const id = idAt(paths, th.path);
        if (id && !want.has(id)) want.set(id, th);
      }
    }
    for (const [id] of this.W.marks) if (!want.has(id)) { const b = this.ws && this.ws.getBlockById(id); if (b) b.getSvgRoot().classList.remove('bfx-run', ...RUN_CLS); }
    for (const [id, th] of want) {
      const b = this.ws.getBlockById(id); if (!b) continue;
      const g = b.getSvgRoot();
      g.classList.remove(...RUN_CLS); g.classList.add('bfx-run', RUN_CLS[(th.n || 0) % RUN_CLS.length]);
    }
    this.W.marks = want;
    this.placeLabels();
  }
  placeLabels() {
    if (!this.labels) return;
    const out = [];
    if (this.ws && this.W.marks.size) {
      const c = this.canvas.getBoundingClientRect();
      for (const [id, th] of this.W.marks) {
        const b = this.ws.getBlockById(id); if (!b) continue;
        const path = b.getSvgRoot().querySelector(':scope > .blocklyPath'); if (!path) continue;
        const r = path.getBoundingClientRect();
        if (r.bottom < c.top || r.top > c.bottom) continue;
        const d = this.el('div', { className: 'bfx-lbl', textContent: waitText(th) });
        d.style.left = Math.round(Math.min(r.right - c.left + 6, c.width - 150)) + 'px';
        d.style.top = Math.round(r.top - c.top) + 'px';
        d.style.borderLeftColor = RUN_COLOURS[(th.n || 0) % RUN_COLOURS.length];
        out.push(d);
      }
    }
    this.labels.replaceChildren(...out);
  }
  // The panel above the canvas: LEDs, variables, threads, events.
  drawWatch() {
    if (!this.watchSrc) { this.watchEl.replaceChildren(); return; }
    const el = this.el, snap = this.W.snap || {};
    const leds = el('div', { className: 'bfx-leds', title: 'The LEDs, as the engine draws them' });
    const hex = String(snap.leds || '');
    for (let i = 0; i + 6 <= hex.length && i < 6 * 64; i += 6) { const sp = el('span'); sp.style.background = '#' + hex.slice(i, i + 6); leds.append(sp); }
    const vars = el('div', { className: 'bfx-vars' });
    for (const [k, v] of Object.entries(snap.vars || {})) {
      const chip = el('button', { type: 'button', className: 'bfx-chip', textContent: `${k} ${v}`, title: this.opts.onSetVar ? `Set ${k}` : k });
      if (this.opts.onSetVar) chip.onclick = () => { const nv = this.ask(`New value for ${k}`, String(v)); if (nv != null && nv !== '' && Number.isFinite(+nv)) this.opts.onSetVar(k, +nv, this.watchSrc); };
      vars.append(chip);
    }
    const ths = el('div', { className: 'bfx-threads' });
    if (snap.state) ths.append(el('span', { className: 'bfx-muted', textContent: `state ${snap.state}` }));
    for (const th of snap.threads || []) {
      const chip = el('button', { type: 'button', className: 'bfx-chip', title: `${th.page} at ${th.path}: open the page` });
      const dot = el('i'); dot.style.background = RUN_COLOURS[(th.n || 0) % RUN_COLOURS.length];
      chip.append(dot, `${th.page}${th.parent != null && th.parent >= 0 ? ' (branch)' : ''}: ${waitText(th)}`);
      chip.onclick = () => { if (this.doc.order.includes(th.page)) this.show(th.page); };
      ths.append(chip);
    }
    if (!(snap.threads || []).length) ths.append(el('span', { className: 'bfx-muted', textContent: this.W.snap ? 'no page running' : 'waiting for the first trace…' }));
    const tl = el('div', { className: 'bfx-tl', title: 'What happened, newest first (board ms)' });
    for (const r of this.W.recs.slice().reverse()) tl.append(el('div', { className: 'bfx-rec bfx-rec-' + r.k + (r.ok === false ? ' bfx-bad' : '') }, recText(r)));
    this.watchEl.replaceChildren(el('div', { className: 'bfx-wl' }, el('b', { textContent: this.watchSrc === 'board' ? 'Board' : 'Simulator' }), leds, vars), ths, tl);
  }
  ask(msg, def) { return (this.opts.prompt || (m => window.prompt(m, def)))(msg, def); }
  addPage() {
    let name = this.ask('Name of the new page', 'Page ' + (this.doc.order.length + 1));
    if (name == null) return;
    name = String(name).trim();
    if (!name || this.doc.order.includes(name)) return;
    this.save();
    this.doc.order.push(name);
    this.doc.pages[name] = pageCanvas(name, 'state', 2);
    if (!this.doc.idle) this.doc.idle = name;
    this.syncCtx(); this.show(name); this.emit();
  }
  renamePage() {
    const old = this.cur;
    let nu = this.ask('New name for the page "' + old + '"', old);
    if (nu == null) return;
    nu = String(nu).trim();
    if (!nu || nu === old || this.doc.order.includes(nu)) return;
    this.save();
    this.doc.order = this.doc.order.map(n => n === old ? nu : n);
    this.doc.pages[nu] = this.doc.pages[old]; delete this.doc.pages[old];
    renamePageRefs(this.doc, old, nu);
    this.cur = null; this.syncCtx(); this.show(nu); this.emit();
  }
  deletePage() {
    const name = this.cur;
    if (!(this.opts.confirm || (m => window.confirm(m)))('Delete the page "' + name + '" and its blocks?')) return;
    this.doc.order = this.doc.order.filter(n => n !== name);
    delete this.doc.pages[name];
    this.cur = null; this.syncCtx(); this.show(''); this.emit();
  }
}

// Same JSON, key order aside.
function same(a, b) {
  if (a === b) return true;
  if (typeof a !== typeof b || a === null || b === null || typeof a !== 'object') return false;
  if (Array.isArray(a) !== Array.isArray(b)) return false;
  if (Array.isArray(a)) return a.length === b.length && a.every((x, i) => same(x, b[i]));
  const ka = Object.keys(a).filter(k => a[k] !== undefined), kb = Object.keys(b).filter(k => b[k] !== undefined);
  return ka.length === kb.length && ka.every(k => same(a[k], b[k]));
}

const api = { decompile, compile, define, Editor, ctx, same, renamePageRefs, renameInDoc, renameInProfile, pageCanvas, pageToolbox, mainToolbox,
  walkJsonBlocks, pathIds, startIds, idAt, waitText, recText };
root.BfxBlocks = api;
if (typeof module === 'object' && module.exports) module.exports = api;
})(typeof window !== 'undefined' ? window : globalThis);
