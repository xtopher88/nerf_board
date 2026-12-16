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

// The compiled examples load in the engine without an issue.
const BlasterEngine = require('../engine.js');
BlasterEngine().then(M => {
  const load = M.cwrap('bfx_load', 'string', ['string', 'string']);
  const cfg = strip(read('firmware/examples/config.json'));
  for (const [name, P] of Object.entries(examples)) {
    const r = JSON.parse(load(JSON.stringify(B.compile(B.decompile(P))), cfg));
    check(r.ok && r.issues.length === 0, `${name} compiled loads cleanly: ${JSON.stringify(r.issues)}`);
  }
  const r = JSON.parse(load(JSON.stringify(B.compile(B.decompile(every))), cfg));
  check(r.ok && r.issues.some(i => /unknown block/.test(i.msg)), 'the engine still sees the unknown block');
  console.log(failures ? `${failures} of ${checks} checks failed` : `ok (${checks} checks)`);
  process.exitCode = failures ? 1 : 0;
});
