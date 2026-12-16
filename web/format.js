// The profile and config.json formats, for both pages (index.html and phone.html): the tables the editors are built
// from, and the config.json helpers. Plain globals, no build step. The engine (engine.js) is what checks a profile;
// these only describe it to the editors. schema/profile.schema.json and schema/config.schema.json are the reference.
'use strict';

// ---------- profile format tables ----------
const FORMAT = 'blaster-fx-profile/2';
// The block kinds by their key, in the order the engine recognises them (a sound's "wait" option is not a wait block).
const BLOCK_KEYS = ['sound', 'light', 'stop', 'set', 'change', 'if', 'repeat', 'repeat_while', 'together', 'goto', 'start', 'end', 'power',
  'wait_for', 'wait_until', 'wait'];
const blockType = b => b && typeof b === 'object' && !Array.isArray(b) ? BLOCK_KEYS.find(k => k in b) : undefined;
// Every block of a profile, nested ones too: fn(block, type).
function forEachBlock(P, fn) {
  const walk = list => {
    if (!Array.isArray(list)) return;
    for (const b of list) {
      const t = blockType(b); fn(b, t);
      if (!t) continue;
      walk(b.then); walk(b.else); walk(b.do);
      if (t === 'together' && Array.isArray(b.together)) b.together.forEach(walk);
    }
  };
  for (const pg of Object.values((P && P.pages) || {})) if (pg && typeof pg === 'object') { walk(pg.do); walk(pg.stopped); }
}
// The sound files a profile names, with how many blocks name each.
function profileSounds(P) {
  const m = new Map();
  forEachBlock(P, (b, t) => { if (t === 'sound') for (const s of [].concat(b.sound)) if (s) m.set(s, (m.get(s) || 0) + 1); });
  return m;
}
// layer: base effects stay until replaced (or for_ms); top effects play over the base for ms, then end
const EFFECTS = {
  solid:   { layer: 'base', p: ['color', 'leds'], help: 'steady colour' },
  pulse:   { layer: 'base', p: ['color', 'leds', 'period_ms'], period: 2000, help: 'breathes in and out' },
  chase:   { layer: 'base', p: ['color', 'leds', 'period_ms'], period: 600, help: 'a dot runs along the LEDs' },
  sparkle: { layer: 'base', p: ['color', 'leds'], help: 'random twinkles' },
  flicker: { layer: 'base', p: ['color', 'leds'], help: 'fire-like flicker' },
  rainbow: { layer: 'base', p: ['leds', 'period_ms'], period: 3000, help: 'colour wheel' },
  bar:     { layer: 'base', p: ['color', 'color2', 'leds', 'value'], help: 'shows a variable (or the battery) as a bar' },
  ramp:    { layer: 'base', p: ['color', 'leds', 'ms'], ms: 800, help: 'brightens over ms, then holds' },
  flash:   { layer: 'top', p: ['color', 'leds', 'ms'], ms: 60, help: 'full on for ms' },
  fade:    { layer: 'top', p: ['color', 'leds', 'ms'], ms: 400, help: 'full on, then fades out over ms' },
  muzzle:  { layer: 'top', p: ['color', 'leds', 'ms'], ms: 150, color: '#ff6000', help: 'white-hot, then fades through the colour' },
  sweep:   { layer: 'top', p: ['color', 'leds', 'ms'], ms: 400, help: 'fills along the LEDs over ms' },
  off:     { layer: 'base', p: ['leds'], help: 'clears this layer on these LEDs' },
};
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
