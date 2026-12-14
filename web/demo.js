// A pretend board for phone.html?demo: the page works the same with no board and no Bluetooth. It answers the real
// protocol (link.js frames, MessagePack and all) from files in memory, seeded with the example profiles that
// index.html carries, and streams a sensor that sits level, then tips its nose up, over and over.
//
//   const board = await NerfDemo.connect({ onEvent, onDisconnect, onLog });   // the same shape as NerfBle.connect
(function (root) {
  'use strict';
  const L = root.NerfLink, enc = new TextEncoder();
  const CONFIG = `{
  // The board's own settings (a demo board: nothing here is real).
  "leds": {
    "type": "apa102",
    "count": 10,
    "order": "BGR",
    "max_ma": 400,
    "ma_per_channel": 20,
    "groups": { "muzzle": "0-2", "bar": "3-9" }
  },
  "imu": {
    "mount": { "forward": "+x", "up": "+z" },
    "gyro_bias_dps": [0, 0, 0]
  },
  "profile": "rifle"
}
`;
  // A short, quiet, valid WAV: 22050 Hz, 16-bit mono.
  function wav(ms) {
    const n = Math.round(22050 * ms / 1000), b = new Uint8Array(44 + n * 2), d = new DataView(b.buffer);
    const s = (o, t) => { for (let i = 0; i < t.length; i++) b[o + i] = t.charCodeAt(i); };
    s(0, 'RIFF'); d.setUint32(4, 36 + n * 2, true); s(8, 'WAVEfmt '); d.setUint32(16, 16, true); d.setUint16(20, 1, true);
    d.setUint16(22, 1, true); d.setUint32(24, 22050, true); d.setUint32(28, 44100, true); d.setUint16(32, 2, true);
    d.setUint16(34, 16, true); s(36, 'data'); d.setUint32(40, n * 2, true);
    return b;
  }
  // The examples, from index.html's generated block (tools/web_embed.py).
  async function examples() {
    try {
      const text = await (await fetch('index.html')).text();
      const m = text.match(/const EXAMPLE_FILES = \{\n([\s\S]*?)\n\};/);
      return JSON.parse(`{${m[1].replace(/,\s*$/, '')}}`);   // the block ends with a comma
    } catch (e) {
      return { rifle: { format: 'blaster-fx-profile/1', name: 'Rifle', modes: [{ name: 'Single', rules: [{ when: 'trigger.press', do: [{ sound: 'fire1.wav' }] }] }] } };
    }
  }
  function soundsOf(p) {
    const out = new Set(), walk = list => (list || []).forEach(a => { if (a && a.sound) [].concat(a.sound).forEach(s => out.add(s)); });
    (p.rules || []).forEach(r => walk(r.do)); (p.modes || []).forEach(m => (m.rules || []).forEach(r => walk(r.do)));
    Object.values(p.sequences || {}).forEach(walk);
    return [...out];
  }

  // The drive, kept across connections (a restart keeps what was saved), until the page is reloaded.
  let drive = null;
  async function seed() {
    const files = new Map();
    files.set('config.json', enc.encode(CONFIG));
    const ex = await examples();
    for (const [dir, p] of Object.entries(ex)) {
      files.set(`profiles/${dir}/profile.json`, enc.encode(JSON.stringify(p, null, 2) + '\n'));
      soundsOf(p).forEach((s, i) => { if (i % 4 !== 3) files.set(`profiles/${dir}/${s}`, wav(150 + 40 * i)); });   // a few missing, to show it
    }
    files.set('sounds/beep.wav', wav(440));        // shared sounds; one name with a space
    files.set('sounds/power up.wav', wav(330));
    return files;
  }

  async function connect(opts = {}) {
    const files = drive || (drive = await seed()), parts = new Map(), TOTAL = 10 * 1048576;
    let client = null, closed = false, streamT = 0, t0 = performance.now(), requests = 0;
    const log = opts.onLog || (() => {});
    const send = (type, seq, obj) => {
      const f = L.frameEncode(type, seq, L.mpPack(obj));
      for (let i = 0; i < f.length; i += 244) { const piece = f.slice(i, i + 244); setTimeout(() => !closed && client.receive(piece), 0); }
    };
    // The sensor: level for 4 s, then the nose up 35 degrees for 4 s, with a little hand shake.
    const pitchAt = ms => { const c = (ms % 8000) / 8000, ramp = x => Math.min(1, Math.max(0, x)); return 35 * (ramp((c - 0.45) * 12) - ramp((c - 0.95) * 12)); };
    function stream(hz) {
      clearInterval(streamT); if (!hz) return;
      let last = performance.now();
      streamT = setInterval(() => {
        const now = performance.now(), t = [], a = [], g = [], step = 1000 / hz;
        for (let ms = last + step; ms <= now; ms += step) {
          const el = ms - t0, th = pitchAt(el) * Math.PI / 180, rate = (pitchAt(el + 5) - pitchAt(el - 5)) / 0.01;
          const n = () => (Math.random() - 0.5) * 6;
          t.push(Math.round(el * 1000));
          a.push(Math.round(Math.sin(th) * 1000 + n()), Math.round(n()), Math.round(Math.cos(th) * 1000 + n()));
          g.push(Math.round(n()), Math.round(-rate * 10 + n()), Math.round(n()));
          last = ms;
        }
        if (t.length) send(L.EVENT, 0, { ev: 'imu', t, a, g, lost: 0 });
      }, 40);
    }
    const used = () => [...files.values()].reduce((s, d) => s + d.length, 0);
    function list(path) {
      const pre = path ? `${path.replace(/\/$/, '')}/` : '', seen = new Map();
      for (const [k, d] of files) {
        if (!k.startsWith(pre)) continue;
        const rest = k.slice(pre.length), i = rest.indexOf('/');
        if (i < 0) seen.set(rest, { name: rest, size: d.length, dir: false });
        else seen.set(rest.slice(0, i), { name: rest.slice(0, i), size: 0, dir: true });
      }
      return [...seen.values()];
    }
    function handle(seq, req) {
      requests++;
      const p = (req.path || '').replace(/^\//, '');
      const reply = r => setTimeout(() => !closed && send(L.REPLY, seq, r), 12 + Math.random() * 18);
      switch (req.op) {
        case 'hello': return reply({ ok: true, fw: 'demo', built: 'not a real board', proto: 1, max_frame: 8192, chunk: 4096, mtu: 247, transport: 'demo', name: 'NERF-DEMO', hw: 'rev B' });
        case 'status': return reply({ ok: true, status: {
          power: { vbat_mv: 3880 + Math.round(Math.random() * 20), usb: false, charging: false, charge: 'none', battery: 'ok' },
          link: { mtu: 247, phy: '2M', interval_ms: 15, requests, errors: 0, bad_frames: 0 },
          storage: { owner: 'link', free: TOTAL - used(), total: TOTAL },
          imu: { ok: true, pitch: pitchAt(performance.now() - t0), roll: 0 },
          init: { power: 'ok', storage: 'ok', leds: 'ok', audio: 'ok', imu: 'ok', link: 'ok' } } });
        case 'exec': return reply({ ok: true, result: 'PASS', text: `(demo) ${req.line}`, truncated: false });
        case 'imu.stream': stream(req.hz | 0); return reply({ ok: true, hz: req.hz | 0, every_ms: 40 });
        case 'reboot': reply({ ok: true }); setTimeout(() => drop(), 200); return;
        case 'file.list': return reply({ ok: true, entries: list(p) });
        case 'file.read': {
          const d = files.get(p); if (!d) return reply({ ok: false, error: `read ${p}: no such file` });
          const data = d.slice(req.at, req.at + req.len);
          return reply({ ok: true, data, size: d.length, eof: req.at + data.length >= d.length });
        }
        case 'file.write': {
          const cur = parts.get(p) || new Uint8Array(0), base = req.at === 0 ? new Uint8Array(0) : cur;
          if (req.at !== 0 && req.at !== cur.length) return reply({ ok: false, error: `write at ${req.at}, but ${p}.part has ${cur.length} bytes` });
          const n = new Uint8Array(base.length + req.data.length); n.set(base); n.set(req.data, base.length); parts.set(p, n);
          return reply({ ok: true, size: n.length, board_ms: 25 });
        }
        case 'file.commit': {
          const d = parts.get(p);
          if (!d || d.length !== req.size || L.crc32(d) !== req.crc32) return reply({ ok: false, error: 'check failed: the old file is kept' });
          files.set(p, d); parts.delete(p); return reply({ ok: true, size: d.length });
        }
        case 'file.delete': {
          if (files.delete(p)) return reply({ ok: true });
          return reply(list(p).length ? { ok: false, error: `delete ${p}: not empty` } : { ok: false, error: `delete ${p}: no such file` });
        }
      }
      reply({ ok: false, error: `unknown op: ${req.op}` });
    }
    const reader = new L.FrameReader((t, s, body) => { if (t === L.REQUEST) handle(s, L.mpUnpack(body)); });
    client = new L.Client(async frame => { await new Promise(r => setTimeout(r, 2)); reader.feed(frame); },
      { onEvent: opts.onEvent, onLog: log, timeoutMs: opts.timeoutMs });
    function drop() {
      if (closed) return; closed = true; clearInterval(streamT); client.close('the board disconnected');
      if (opts.onDisconnect) opts.onDisconnect();
    }
    await new Promise(r => setTimeout(r, 300));
    const hello = await client.start();
    log('connected to the demo board');
    const device = { name: 'NERF-DEMO', demo: true };
    return {
      device, client, hello, name: device.name, writeSize: 244,
      get connected() { return !closed; },
      async batteryPercent() { return 71; },
      disconnect() { const was = opts.onDisconnect; opts.onDisconnect = null; drop(); if (was) was(); },
    };
  }
  root.NerfDemo = { supported: () => true, whyNot: () => '', connect };
})(typeof self !== 'undefined' ? self : this);
