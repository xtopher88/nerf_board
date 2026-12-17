// The block editor's compile and decompile (web/blocks.js), without a browser:
//   node web/test/blocks_test.js
// Every example, and a profile with every kind of block, must come back the same from compile(decompile(p)), and the
// compiled examples must load in the engine (web/engine.js) without an issue. web/test/blocks_test.html does the same
// through Blockly itself.
'use strict';
const fs = require('fs');
const path = require('path');
const B = require('../blocks.js');

const root = path.join(__dirname, '..', '..');
const read = p => fs.readFileSync(path.join(root, p), 'utf8');
const strip = s => s.replace(/("(?:[^"\\]|\\.)*")|\/\/[^\n]*|\/\*[\s\S]*?\*\//g, (m, str) => str || '');
let checks = 0, failures = 0;
const check = (ok, what) => { checks++; if (!ok) { failures++; console.log('  FAIL ' + what); } };

// Where two JSON values differ, for messages.
function diff(a, b, at = '') {
  if (B.same(a, b)) return null;
  if (a && b && typeof a === 'object' && typeof b === 'object' && Array.isArray(a) === Array.isArray(b)) {
    for (const k of new Set([...Object.keys(a), ...Object.keys(b)])) { const d = diff(a[k], b[k], at + '/' + k); if (d) return d; }
  }
  return `${at || '/'}: ${JSON.stringify(a)} vs ${JSON.stringify(b)}`;
}
function roundTrip(P, what) {
  const doc = JSON.parse(JSON.stringify(B.decompile(P)));  // the doc is plain JSON (it is kept in localStorage)
  const back = B.compile(doc);
  check(B.same(P, back), `${what} round trip: ${diff(P, back)}`);
  return doc;
}

const examples = {};
for (const name of ['rifle', 'charge_pistol']) {
  examples[name] = JSON.parse(strip(read(`firmware/examples/profiles/${name}/profile.json`)));
  const doc = roundTrip(examples[name], name);
  check(doc.order.length === Object.keys(examples[name].pages).length, `${name}: a canvas per page`);
  check(!JSON.stringify(doc).includes('bfx_raw'), `${name}: every block shows as a block, none as JSON`);
}

// Every kind of block and value, and the things the blocks cannot show (shared with blocks_test.html).
const every = JSON.parse(read('web/test/every_block.json'));
const doc = roundTrip(every, 'every block');
check(JSON.stringify(doc).includes('bfx_raw_start') && JSON.stringify(doc).includes('"type":"bfx_raw"'), 'unknown things kept as JSON blocks');

// Start blocks run in their order on the Main page: moving one changes the order.
const starts = doc.main.blocks.blocks;
[starts[0].y, starts[1].y] = [starts[1].y, starts[0].y];
const moved = B.compile(doc);
check(moved.main.starts[0].on === 'side.held' && moved.main.starts[1].on === 'trigger.press', 'start blocks in their order on the canvas');

// Renaming a page renames the blocks that name it.
const d2 = B.decompile(examples.rifle);
d2.order = d2.order.map(n => n === 'Ready' ? 'Standby' : n);
d2.pages.Standby = d2.pages.Ready; delete d2.pages.Ready;
B.renamePageRefs(d2, 'Ready', 'Standby');
const renamed = B.compile(d2);
check(renamed.main.idle === 'Standby' && renamed.pages.Standby && !renamed.pages.Ready, 'idle page renamed');

// A new page's canvas compiles to an empty page.
const d3 = B.decompile({ format: 'blaster-fx-profile/2', name: 'New', main: { idle: 'Ready', starts: [] }, pages: {} });
d3.order.push('Ready'); d3.pages.Ready = B.pageCanvas('Ready', 'state', 1);
check(B.same(B.compile(d3).pages.Ready, { kind: 'state', priority: 1, do: [] }), 'a new page');

// Renaming a variable, motion, LED group or sound outside the blocks: the blocks follow (renameInProfile is what the
// pages use with no editor open; the editor's rename uses renameInDoc the same way).
const pistol = JSON.parse(JSON.stringify(examples.charge_pistol));
let r1 = B.renameInProfile(pistol, 'var', 'ammo', 'rounds');
check(JSON.stringify(r1.main.starts[2].if) === '["==","rounds",0]' && r1.pages.Ready.do[1].value === 'rounds'
  && JSON.stringify(r1.pages.Reload.do[1]) === '{"set":"rounds","to":"rounds.max"}' && JSON.stringify(r1.pages.Stun.do[2]) === '{"change":"rounds","by":-1}',
  'a variable rename reaches conditions, light bars, set, change and .max');
r1 = B.renameInProfile(pistol, 'motion', 'point_down', 'aim_down');
check(r1.main.starts.some(s => s.on === 'motion.aim_down') && r1.pages['Pointed down'].do[3].wait_for === 'motion.aim_down.end', 'a motion rename reaches start and wait-for blocks');
r1 = B.renameInProfile(pistol, 'group', 'muzzle', 'tip');
check(r1.pages.Stun.do[1].leds === 'tip' && r1.pages.Blast.stopped[1].leds === 'tip', 'an LED group rename reaches light blocks');
r1 = B.renameInProfile(pistol, 'sound', 'FIRE2.wav', 'pew.wav');
check(JSON.stringify(r1.pages.Blast.do[1].then[0].sound) === '["fire1.wav","pew.wav","fire3.wav"]', 'a sound rename, in any case, reaches "play one of"');
r1 = B.renameInProfile(pistol, 'sound', 'stun.wav', 'zap.wav');
check(r1.pages.Stun.do[0].sound === 'zap.wav', 'a sound rename reaches "play"');
check(B.same(pistol, examples.charge_pistol), 'renameInProfile leaves the profile it is given as it was');

// Block paths (the engine's ThreadView::path) map to Blockly ids and back: every path pathIds gives leads, in the
// compiled profile, to the block made from the block with that id.
function withIds(ws, tag) { let n = 0; B.walkJsonBlocks(ws, b => { b.id = `${tag}-${n++}`; }); return ws; }
function resolve(page, path) {
  const parts = path.split('.');
  let list = page[parts[0]], blk = null;
  for (let i = 1; i < parts.length;) {
    blk = list[+parts[i++]];
    if (i >= parts.length) return blk;
    const key = parts[i++];
    list = key === 'together' ? blk.together[+parts[i++]] : blk[key];
  }
  return blk;
}
function blockById(ws, id) { let f = null; B.walkJsonBlocks(ws, b => { if (b.id === id) f = b; }); return f; }
{
  const doc = B.decompile(every);
  for (const n of doc.order) withIds(doc.pages[n], n);
  withIds(doc.main, 'main');
  const P = B.compile(doc);
  let paths = 0, deep = 0, branch = 0;
  for (const n of doc.order) {
    const map = B.pathIds(doc.pages[n]);
    for (const [path, id] of Object.entries(map)) {
      paths++; if (path.split('.').length > 2) deep++; if (path.includes('together')) branch++;
      const one = JSON.parse(JSON.stringify(B.compile({ ...doc, order: [n], pages: { [n]: { blocks: { languageVersion: 0, blocks: [{ ...B.pageCanvas(n, 'state', 1).blocks.blocks[0],
        inputs: { DO: { block: { ...blockById(doc.pages[n], id), next: undefined } } } }] } } } }).pages[n].do[0]));
      check(B.same(resolve(P.pages[n], path), one), `${n} ${path} is the block ${id}: ${JSON.stringify(resolve(P.pages[n], path))} vs ${JSON.stringify(one)}`);
    }
  }
  check(paths > 20 && deep > 3 && branch > 0, `paths checked: ${paths}, nested ${deep}, in branches ${branch}`);
  check(B.idAt({ 'do.1': 'x' }, 'do.1.then.4') === 'x' && B.idAt({}, 'do.0') === null, 'idAt falls back to the enclosing block');
  // Start blocks: compile's order (top to bottom, then left to right), whatever order the canvas lists them in.
  const m = withIds(B.decompile(examples.rifle).main, 's');
  const blocks = m.blocks.blocks;
  [blocks[0].y, blocks[1].y] = [blocks[1].y, blocks[0].y];
  blocks.reverse();
  const ids = B.startIds(m), Pm = B.compile({ ...B.decompile(examples.rifle), main: m });
  check(ids.length === Pm.main.starts.length && ids.every((id, i) => blocks.find(b => b.id === id).fields.PAGE === Pm.main.starts[i].page),
    'startIds in the compiled order');
  check(B.waitText({ wait: 'time', left: 350 }) === 'waiting 350 ms' && B.waitText({ wait: 'sound', sound: 3 }) === 'waiting for sound', 'wait labels');
}

// The compiled examples load in the engine without an issue.
const BlasterEngine = require('../engine.js');
BlasterEngine().then(M => {
  const load = M.cwrap('bfx_load', 'string', ['string', 'string']);
  const cfg = strip(read('firmware/examples/config.json'));
  for (const [name, P] of Object.entries(examples)) {
    const r = JSON.parse(load(JSON.stringify(B.compile(B.decompile(P))), cfg));
    check(r.ok && r.issues.length === 0, `${name} compiled loads cleanly: ${JSON.stringify(r.issues)}`);
  }
  // The engine's own paths land on the right blocks: the rifle's Fire page, waiting in its burst.
  {
    const api = { power: M.cwrap('bfx_power', null, ['number', 'number']), advance: M.cwrap('bfx_advance', null, ['number']),
      inject: M.cwrap('bfx_inject', 'string', ['string', 'number']), trace: M.cwrap('bfx_trace', 'string', ['number', 'number']),
      setVar: M.cwrap('bfx_set_var', 'number', ['string', 'number', 'number']), drain: M.cwrap('bfx_drain', 'string', []) };
    const doc = B.decompile(examples.rifle);
    for (const n of doc.order) withIds(doc.pages[n], n);
    load(JSON.stringify(B.compile(doc)), cfg);
    api.power(1, 0); api.advance(3000); api.setVar('mode', 1, 3000); api.trace(3000, 1);
    api.inject('trigger.press', 3010);
    const tr = JSON.parse(api.trace(3020, 1)), th = (tr.snap.threads || []).find(x => x.page === 'Fire');
    const id = th && B.idAt(B.pathIds(doc.pages.Fire), th.path), blk = id && blockById(doc.pages.Fire, id);
    check(blk && blk.type === 'bfx_wait' && th.wait === 'time', `engine path ${th && th.path} is the burst's wait block: ${blk && blk.type}`);
    api.power(0, 3100); api.advance(9000); api.drain();
  }
  const r = JSON.parse(load(JSON.stringify(B.compile(B.decompile(every))), cfg));
  check(r.ok && r.issues.some(i => /unknown block/.test(i.msg)), 'the engine still sees the unknown block');
  console.log(failures ? `${failures} of ${checks} checks failed` : `ok (${checks} checks)`);
  process.exitCode = failures ? 1 : 0;
});
