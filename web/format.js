// The profile and config.json formats, for both pages (index.html and phone.html): the tables the editors are built
// from, and the config.json helpers. Plain globals, no build step. The engine (engine.js) is what checks a profile;
// these only describe it to the editors. schema/profile.schema.json and schema/config.schema.json are the reference.
'use strict';

// ---------- profile format tables ----------
const FORMAT = 'blaster-fx-profile/1';
const BTN_EV = ['press', 'release', 'click', 'double', 'hold', 'repeat'];
const EVENT_HELP = {
  press: 'the moment it is pressed. Use this for firing', release: 'when let go. held_ms says how long it was held',
  click: 'pressed and released once, after the double-click window has passed', double: 'two quick presses',
  hold: 'held down for hold_ms', repeat: 'every repeat_ms while still held, after hold',
  boot: 'turned on (the first mode is active)', shutdown: 'about to turn off. Sounds and lights have 1.5 s',
  'mode.enter': 'a new mode became active', idle: 'nothing pressed and no motion for the mode\'s idle time',
  wake: 'the first button or motion after idle', 'battery.low': 'the battery fell below 3.5 V',
  'usb.in': 'USB plugged in', 'usb.out': 'USB unplugged',
  'ammo.empty': 'ammo reached 0', 'ammo.low': 'ammo reached the low level', 'ammo.full': 'ammo refilled to capacity',
};
function eventGroups(P) {
  const mot = Object.entries(P.motions || {}).flatMap(([n, d]) =>
    d.type === 'tilt' ? [[`motion.${n}`, `motion.${n}`, 'entered the tilt'], [`motion.${n}.end`, `motion.${n}.end`, 'left the tilt']] : [[`motion.${n}`, `motion.${n}`]]);
  const btn = b => BTN_EV.map(e => [`${b}.${e}`, `${b}.${e}`, EVENT_HELP[e]]);
  return [
    { group: 'Trigger', items: btn('trigger') }, { group: 'Mode button', items: btn('mode') }, { group: 'Motion', items: mot },
    { group: 'Power and time', items: ['boot', 'shutdown', 'mode.enter', 'idle', 'wake', 'battery.low', 'usb.in', 'usb.out'].map(e => [e, e, EVENT_HELP[e]]) },
    { group: 'Ammo', items: ['ammo.empty', 'ammo.low', 'ammo.full'].map(e => [e, e, EVENT_HELP[e]]) },
  ];
}
// layer: base effects stay until replaced; top effects play over the base for ms, then end
const EFFECTS = {
  solid:   { layer: 'base', p: ['color', 'leds'], help: 'steady colour' },
  pulse:   { layer: 'base', p: ['color', 'leds', 'period_ms'], period: 2000, help: 'breathes in and out' },
  chase:   { layer: 'base', p: ['color', 'leds', 'period_ms'], period: 600, help: 'a dot runs along the LEDs' },
  sparkle: { layer: 'base', p: ['color', 'leds'], help: 'random twinkles' },
  flicker: { layer: 'base', p: ['color', 'leds'], help: 'fire-like flicker' },
  rainbow: { layer: 'base', p: ['leds', 'period_ms'], period: 3000, help: 'colour wheel' },
  bar:     { layer: 'base', p: ['color', 'color2', 'leds', 'value'], help: 'shows ammo or battery as a bar' },
  ramp:    { layer: 'base', p: ['color', 'leds', 'ms'], ms: 800, help: 'brightens over ms, then holds' },
  flash:   { layer: 'top', p: ['color', 'leds', 'ms'], ms: 60, help: 'full on for ms' },
  fade:    { layer: 'top', p: ['color', 'leds', 'ms'], ms: 400, help: 'full on, then fades out over ms' },
  muzzle:  { layer: 'top', p: ['color', 'leds', 'ms'], ms: 150, color: '#ff6000', help: 'white-hot, then fades through the colour' },
  sweep:   { layer: 'top', p: ['color', 'leds', 'ms'], ms: 400, help: 'fills along the LEDs over ms' },
  off:     { layer: 'base', p: ['leds'], help: 'clears this layer on these LEDs' },
};
const ACTIONS = ['sound', 'stop', 'light', 'ammo', 'mode', 'wait', 'run', 'power'];
const ACTION_DEFAULTS = {
  sound: () => ({ sound: 'fire.wav' }), stop: () => ({ stop: 'all' }), light: () => ({ light: 'flash', color: '#ffffff', ms: 60 }),
  ammo: () => ({ ammo: -1 }), mode: () => ({ mode: 'next' }), wait: () => ({ wait: 200 }),
  run: P => ({ run: Object.keys((P && P.sequences) || {})[0] || '' }), power: () => ({ power: 'off' }),
};
const actionType = a => a && typeof a === 'object' ? ACTIONS.find(k => k in a) : undefined;
const AXIS_S = [['-x', '-x: back (recoil)'], ['+x', '+x: forward'], ['+y', '+y: left'], ['-y', '-y: right'], ['+z', '+z: up'], ['-z', '-z: down']];
const AXIS_R = [['x', 'x: back, then forward'], ['y', 'y: right, then left'], ['z', 'z: down, then up']];
const AXIS_T = [['x', 'x: roll, either way'], ['+x', '+x: roll right'], ['-x', '-x: roll left'], ['y', 'y: pitch, either way'], ['-y', '-y: nose up'],
  ['+y', '+y: nose down'], ['z', 'z: turn, either way'], ['+z', '+z: turn left'], ['-z', '-z: turn right']];
const MOTION_TYPES = {
  spike: { help: 'A sharp push along one axis: recoil, a bump, a thrust.', def: { axis: '-x', g: 2.5, cooldown_ms: 150 },
    params: [['axis', AXIS_S, 'axis'], ['g', 'num', 'peak g', 'Acceleration with gravity removed'], ['cooldown_ms', 'num', 'cooldown ms']] },
  rack: { help: 'A pull one way, then a push back, within a time: racking a slide or pump.', def: { axis: 'x', g: 1.2, within_ms: 500, cooldown_ms: 600 },
    params: [['axis', AXIS_R, 'axis'], ['g', 'num', 'peak g'], ['within_ms', 'num', 'within ms'], ['cooldown_ms', 'num', 'cooldown ms']] },
  turn: { help: 'Turning faster than a rate for a time: a flick, a spin, a swing.', def: { axis: 'x', dps: 500, min_ms: 150, cooldown_ms: 1000 },
    params: [['axis', AXIS_T, 'about'], ['dps', 'num', '°/s'], ['min_ms', 'num', 'for at least ms'], ['cooldown_ms', 'num', 'cooldown ms']] },
  tilt: { help: 'Held at an angle: aiming up, pointing at the floor, on its side. Also gives <name>.end when it leaves.', def: { angle: 'pitch', op: 'above', deg: 50, hold_ms: 300 },
    params: [['angle', [['pitch', 'pitch (nose up +)'], ['roll', 'roll (right +)']], 'angle'], ['op', [['above', 'above'], ['below', 'below']], ''], ['deg', 'num', '°'], ['hold_ms', 'num', 'held ms']] },
  shake: { help: 'Several sharp moves in any direction in a short time.', def: { g: 1.5, count: 3, within_ms: 800, cooldown_ms: 1000 },
    params: [['g', 'num', 'peak g'], ['count', 'num', 'moves'], ['within_ms', 'num', 'within ms'], ['cooldown_ms', 'num', 'cooldown ms']] },
};
const COND_VARS = ['ammo', 'capacity', 'held_ms', 'repeat', 'pitch', 'roll', 'battery'];

// ---------- config.json ----------
// JSON with // and /* */ comments, as the board reads it.
function stripComments(s) {
  let out = '', i = 0, inS = false;
  while (i < s.length) {
    const c = s[i];
    if (inS) { out += c; if (c === '\\') { out += s[i + 1] || ''; i += 2; continue; } if (c === '"') inS = false; i++; continue; }
    if (c === '"') { inS = true; out += c; i++; continue; }
    if (c === '/' && s[i + 1] === '/') { while (i < s.length && s[i] !== '\n') i++; continue; }
    if (c === '/' && s[i + 1] === '*') { const j = s.indexOf('*/', i + 2); i = j < 0 ? s.length : j + 2; continue; }
    out += c; i++;
  }
  return out;
}
// "profile": "<name>" in config.json, keeping its comments and layout. Checked by reading the result back as JSON.
function withActiveProfile(text, name) {
  const want = JSON.stringify(name);
  if (text == null) return `{\n  "profile": ${want}\n}\n`;
  const before = JSON.parse(stripComments(text)), unsafe = new Error('could not set "profile" in config.json safely: edit it on the drive');
  const re = /("profile"\s*:\s*)"(?:[^"\\\n]|\\.)*"/g, hits = [...text.matchAll(re)];
  if (!hits.length && 'profile' in before) throw unsafe;   // there, but not a plain string
  let out;
  if (hits.length) {
    // The last one: comments come before keys in this project's files, and the key is at the end of the examples.
    const m = hits[hits.length - 1]; out = text.slice(0, m.index) + m[1] + want + text.slice(m.index + m[0].length);
  } else {
    const end = text.lastIndexOf('}'), body = text.slice(0, end).replace(/\s*$/, '');
    out = `${body}${body.endsWith('{') ? '' : ','}\n  "profile": ${want}\n${text.slice(end)}`;
  }
  const after = JSON.parse(stripComments(out));
  const strip = o => JSON.stringify({ ...o, profile: undefined });
  if (after.profile !== name || strip(after) !== strip(before)) throw unsafe;
  return out;
}
// "sound": { "volume": <v> } in config.json, keeping its comments and layout. Checked by reading the result back.
function withSoundVolume(text, vol) {
  const want = String(Math.round(vol * 100) / 100);
  if (text == null) return `{\n  "sound": { "volume": ${want} }\n}\n`;
  const before = JSON.parse(stripComments(text)), unsafe = new Error('could not set "sound.volume" in config.json safely: edit it on the drive');
  const snd = before.sound;
  let out;
  if (snd === undefined) {
    const end = text.lastIndexOf('}'), body = text.slice(0, end).replace(/\s*$/, '');
    out = `${body}${body.endsWith('{') ? '' : ','}\n  "sound": { "volume": ${want} }\n${text.slice(end)}`;
  } else if (snd && typeof snd === 'object' && !Array.isArray(snd)) {
    const hits = [...text.matchAll(/("volume"\s*:\s*)(-?[0-9.eE+-]+)/g)];
    if (hits.length === 1) {
      const m = hits[0]; out = text.slice(0, m.index) + m[1] + want + text.slice(m.index + m[0].length);
    } else if (!hits.length && !('volume' in snd)) {
      const opens = [...text.matchAll(/"sound"\s*:\s*\{/g)]; if (opens.length !== 1) throw unsafe;
      const at = opens[0].index + opens[0][0].length, empty = !Object.keys(snd).length;
      out = `${text.slice(0, at)} "volume": ${want}${empty ? ' ' : ','}${text.slice(at)}`;
    } else throw unsafe;
  } else throw unsafe;
  const after = JSON.parse(stripComments(out));
  const strip = o => JSON.stringify({ ...o, sound: { ...(o.sound || {}), volume: undefined } });
  if (after.sound?.volume !== +want || strip(after) !== strip(before)) throw unsafe;
  return out;
}
