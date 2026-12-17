// Runs the built web/engine.js under Node: loads the rifle, boots, fires, and checks the outputs.
//   python tools/web_engine.py --test
'use strict';
const fs = require('fs');
const path = require('path');
const BlasterEngine = require('../engine.js');

const root = path.join(__dirname, '..', '..');
const read = p => fs.readFileSync(path.join(root, p), 'utf8');
let failures = 0;
const check = (ok, what) => { if (!ok) { failures++; console.log('  FAIL ' + what); } };

BlasterEngine().then(M => {
  const api = {
    load: M.cwrap('bfx_load', 'string', ['string', 'string']),
    button: M.cwrap('bfx_button', null, ['number', 'number', 'number']),
    advance: M.cwrap('bfx_advance', null, ['number']),
    render: M.cwrap('bfx_render', 'number', ['number', 'number']),
    count: M.cwrap('bfx_led_count', 'number', []),
    state: M.cwrap('bfx_state', 'string', []),
    drain: M.cwrap('bfx_drain', 'string', []),
    motion: M.cwrap('bfx_motion', null, ['number', 'number', 'number', 'number', 'number', 'number', 'number', 'number']),
    calStart: M.cwrap('bfx_cal_start', null, ['number']),
    soundDone: M.cwrap('bfx_sound_done', null, ['number', 'number']),
    startPage: M.cwrap('bfx_start_page', null, ['number', 'number']),
    inject: M.cwrap('bfx_inject', 'string', ['string', 'number']),
    fire: M.cwrap('bfx_fire_start', 'string', ['number', 'number']),
    setVar: M.cwrap('bfx_set_var', 'number', ['string', 'number', 'number']),
    stopPage: M.cwrap('bfx_stop_page', 'number', ['number', 'number']),
    trace: M.cwrap('bfx_trace', 'string', ['number', 'number']),
  };
  const res = JSON.parse(api.load(read('firmware/examples/profiles/rifle/profile.json'), read('firmware/examples/config.json')));
  check(res.ok && res.issues.length === 0 && res.board_issues.length === 0, 'rifle loads cleanly: ' + JSON.stringify(res));
  check(res.pages.includes('Ready') && res.vars.join() === 'ammo,mode', 'pages and vars listed');

  api.button(0, 1, 0);          // the pull that turns it on
  api.button(0, 0, 100);
  api.advance(1000);
  let out = JSON.parse(api.drain());
  check(out.some(o => o.type === 'play' && o.file === 'boot.wav' && o.id > 0), 'boot sound, with an id');
  check(out.some(o => o.type === 'page' && o.page === 'Ready' && o.what === 'start'), 'Ready after Boot');
  check(!out.some(o => o.type === 'event' && o.name === 'trigger.release'), 'the turn-on pull gives no release');

  api.button(0, 1, 1200);
  api.button(0, 0, 1250);
  api.advance(1260);
  out = JSON.parse(api.drain());
  check(out.some(o => o.type === 'play' && /^fire[12]\.wav$/.test(o.file)), 'a shot');
  check(out.some(o => o.type === 'event' && o.name === 'trigger.press' && o.started[0] === 'Fire'), 'Fire started');
  const st = JSON.parse(api.state());
  check(st.on && st.vars.ammo === 29 && st.state === 'Ready', 'ammo 29, back to Ready: ' + JSON.stringify(st));

  const p = api.render(1200, 1);  // at the shot: white-hot
  const n = api.count();
  const px = M.HEAPU8.slice(p, p + n * 3);
  check(n === 10 && px[0] === 255, 'muzzle LEDs white-hot after the shot');

  // By hand, and the trace: the same records and snapshots as the board's trace.stream.
  JSON.parse(api.trace(1300, 1));
  check(api.setVar('mode', 1, 1300) === 1 && JSON.parse(api.state()).vars.mode === 1, 'set a variable');
  let r = JSON.parse(api.inject('trigger.press', 1310));
  check(r.ok, 'inject trigger.press: ' + JSON.stringify(r));
  let tr = JSON.parse(api.trace(1320, 0));
  check(tr.rec.some(x => x.k === 'start' && x.page === 'Fire' && x.ok) && tr.rec.some(x => x.k === 'var' && x.name === 'ammo' && x.v === 28)
    && tr.rec.some(x => x.k === 'sound' && /^fire/.test(x.file)), 'trace records: start, var, sound: ' + JSON.stringify(tr.rec));
  const th = tr.snap && tr.snap.threads[0];
  check(th && th.page === 'Fire' && th.path === 'do.3.then.0.do.0' && th.wait === 'time' && th.left === 80, 'snapshot: Fire waits in the burst: ' + JSON.stringify(tr.snap));
  check(JSON.parse(api.trace(1330, 0)).snap === null, 'no snapshot when only the time left changed');
  r = JSON.parse(api.inject('trigger.sneeze', 1340));
  check(!r.ok && /no such event/.test(r.error), 'unknown event refused');
  check(api.stopPage(-1, 1350) === 1, 'stop all');
  api.inject('trigger.release', 1360); api.setVar('mode', 0, 1360); api.advance(1400); api.drain();
  // One start block alone: the rifle's Reload start block (side.click) by its place in main.starts.
  const rifle = JSON.parse(read('firmware/examples/profiles/rifle/profile.json').replace(/("(?:[^"\\]|\\.)*")|\/\/[^\n]*/g, (m, str) => str || ''));
  const ri = rifle.main.starts.findIndex(s => s.page === 'Reload');
  JSON.parse(api.trace(1400, 1));
  r = JSON.parse(api.fire(ri, 1410));
  tr = JSON.parse(api.trace(1420, 0));
  check(r.ok && tr.rec.some(x => x.k === 'start' && x.i === ri && x.page === 'Reload' && x.ok), 'fire one start block: ' + JSON.stringify(r) + JSON.stringify(tr.rec));
  check(!JSON.parse(api.fire(99, 1430)).ok, 'fire a start block that is not there');
  api.stopPage(-1, 1440); api.advance(1450); api.drain();

  // A page that waits for its sound: nothing more until the page says the sound ended.
  const wait = {
    format: 'blaster-fx-profile/2', name: 'Wait',
    main: { idle: 'Idle', starts: [{ on: 'side.press', page: 'Talk' }] },
    pages: { Idle: { do: [] }, Talk: { kind: 'background', do: [{ sound: 'a.wav', wait: true }, { sound: 'b.wav' }] } },
  };
  check(JSON.parse(api.load(JSON.stringify(wait), '{}')).issues.length === 0, 'wait profile loads');
  api.drain();
  api.button(1, 1, 1500);
  out = JSON.parse(api.drain());
  const a = out.find(o => o.type === 'play' && o.file === 'a.wav');
  check(a && !out.some(o => o.file === 'b.wav'), 'a plays, b waits');
  api.soundDone(a ? a.id : 0, 1600);
  out = JSON.parse(api.drain());
  check(out.some(o => o.type === 'play' && o.file === 'b.wav' && o.t === 1600), 'b after a ended');
  api.button(1, 0, 1700);

  // Calibration with the board on its side (sensor -y up, +z down the barrel).
  api.calStart(2000);
  let t = 2000;
  const feed = (ax, ay, az, msLen) => { for (let i = 0; i < msLen / 5; i++, t += 5) { api.motion(t, ax, ay, az, 0, 0, 0, 0.005); } };
  feed(0, -1, 0, 1700);
  const s45 = Math.SQRT1_2;
  feed(0, -s45, s45, 1700);   // nose up 45: up has a +x (barrel) part, which is sensor +z
  const cal = JSON.parse(api.state()).cal;
  check(cal.step === 'done' && Math.abs(cal.tilt_deg - 45) < 2, 'calibration done: ' + JSON.stringify(cal));
  if (cal.imu) {
    const m = cal.imu.mount;
    check(m[0][2] > 0.99 && m[2][1] < -0.99, 'mount rows: forward = sensor +z, up = sensor -y: ' + JSON.stringify(m));
  }
  console.log(failures ? `${failures} failed` : 'web engine smoke test passed');
  process.exitCode = failures ? 1 : 0;
});
