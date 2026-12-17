// The board's config protocol: framing, MessagePack and a request/reply client. No transport here: ble.js gives the
// client a write function and feeds it the bytes the board sends. Also loaded by Node for the tests (web/test).
//
//   frame:  COBS( [type:1][seq:1][MessagePack body][crc16:2, big-endian] ) 0x00
//           type 1 request, 2 reply, 3 event; CRC-16/CCITT-FALSE over type, seq and body
//
// The same protocol is in firmware/components/link (C++) and tools/nerf_link.py (Python). All three are checked
// against firmware/test/host/link_vectors.json. See firmware/components/link/README.md for the requests.
(function (root, factory) {
  const m = factory();
  if (typeof module === 'object' && module.exports) module.exports = m; else root.NerfLink = m;
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';
  const REQUEST = 1, REPLY = 2, EVENT = 3;
  const MAX_FRAME = 8192;   // the board's limit before COBS; hello reports it

  // ---------- checksums ----------
  function crc16(u8, crc = 0xFFFF) {
    for (let i = 0; i < u8.length; i++) {
      crc ^= u8[i] << 8;
      for (let k = 0; k < 8; k++) crc = crc & 0x8000 ? ((crc << 1) ^ 0x1021) & 0xFFFF : (crc << 1) & 0xFFFF;
    }
    return crc;
  }
  const CRC32_T = (() => {
    const t = new Uint32Array(256);
    for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; }
    return t;
  })();
  function crc32(u8) {
    let c = 0xFFFFFFFF;
    for (let i = 0; i < u8.length; i++) c = CRC32_T[(c ^ u8[i]) & 0xFF] ^ (c >>> 8);
    return (c ^ 0xFFFFFFFF) >>> 0;
  }

  // ---------- COBS ----------
  function cobsEncode(u8) {
    const out = new Uint8Array(u8.length + Math.ceil(u8.length / 254) + 1);
    let o = 1, codeAt = 0, code = 1;
    for (let i = 0; i < u8.length; i++) {
      const b = u8[i];
      if (b === 0) { out[codeAt] = code; codeAt = o++; code = 1; continue; }
      out[o++] = b; code++;
      if (code === 0xFF) { out[codeAt] = code; codeAt = o++; code = 1; }
    }
    out[codeAt] = code;
    return out.slice(0, o);
  }
  function cobsDecode(u8) {
    const out = new Uint8Array(u8.length);
    let o = 0, i = 0;
    while (i < u8.length) {
      const code = u8[i++];
      if (code === 0) throw new Error('bad COBS');
      for (let k = 1; k < code; k++) {
        if (i >= u8.length || u8[i] === 0) throw new Error('bad COBS');
        out[o++] = u8[i++];
      }
      if (code !== 0xFF && i < u8.length) out[o++] = 0;
    }
    return out.slice(0, o);
  }

  // ---------- MessagePack ----------
  // As the firmware writes it: whole numbers (up to 2^53) as integers, other numbers as float64, Uint8Array as bin.
  const utf8 = new TextEncoder(), utf8d = new TextDecoder();
  function mpPack(v) {
    let buf = new Uint8Array(256), dv = new DataView(buf.buffer), o = 0;
    const room = n => {
      if (o + n <= buf.length) return;
      let len = buf.length * 2; while (len < o + n) len *= 2;
      const nb = new Uint8Array(len); nb.set(buf.subarray(0, o)); buf = nb; dv = new DataView(buf.buffer);
    };
    const u8 = x => { room(1); buf[o++] = x; };
    const be = (n, x, signed) => {
      room(n);
      if (n === 1) signed ? dv.setInt8(o, x) : dv.setUint8(o, x);
      else if (n === 2) signed ? dv.setInt16(o, x) : dv.setUint16(o, x);
      else if (n === 4) signed ? dv.setInt32(o, x) : dv.setUint32(o, x);
      else signed ? dv.setBigInt64(o, BigInt(x)) : dv.setBigUint64(o, BigInt(x));
      o += n;
    };
    const bytes = b => { room(b.length); buf.set(b, o); o += b.length; };
    const w = x => {
      if (x === null || x === undefined) u8(0xC0);
      else if (x === true) u8(0xC3);
      else if (x === false) u8(0xC2);
      else if (typeof x === 'number' && Number.isInteger(x) && Math.abs(x) <= 2 ** 53) {
        const n = x === 0 ? 0 : x;   // -0 is 0
        if (n >= 0) {
          if (n < 128) u8(n);
          else if (n <= 0xFF) { u8(0xCC); be(1, n); }
          else if (n <= 0xFFFF) { u8(0xCD); be(2, n); }
          else if (n <= 0xFFFFFFFF) { u8(0xCE); be(4, n); }
          else { u8(0xCF); be(8, n); }
        } else if (n >= -32) be(1, n, true);
        else if (n >= -128) { u8(0xD0); be(1, n, true); }
        else if (n >= -32768) { u8(0xD1); be(2, n, true); }
        else if (n >= -(2 ** 31)) { u8(0xD2); be(4, n, true); }
        else { u8(0xD3); be(8, n, true); }
      } else if (typeof x === 'number') { u8(0xCB); room(8); dv.setFloat64(o, x); o += 8; }
      else if (typeof x === 'string') {
        const b = utf8.encode(x), n = b.length;
        if (n < 32) u8(0xA0 | n);
        else if (n <= 0xFF) { u8(0xD9); be(1, n); }
        else if (n <= 0xFFFF) { u8(0xDA); be(2, n); }
        else { u8(0xDB); be(4, n); }
        bytes(b);
      } else if (x instanceof Uint8Array || x instanceof ArrayBuffer) {
        const b = x instanceof ArrayBuffer ? new Uint8Array(x) : x, n = b.length;
        if (n <= 0xFF) { u8(0xC4); be(1, n); }
        else if (n <= 0xFFFF) { u8(0xC5); be(2, n); }
        else { u8(0xC6); be(4, n); }
        bytes(b);
      } else if (Array.isArray(x)) {
        const n = x.length;
        if (n < 16) u8(0x90 | n); else if (n <= 0xFFFF) { u8(0xDC); be(2, n); } else { u8(0xDD); be(4, n); }
        for (const it of x) w(it);
      } else if (typeof x === 'object') {
        const ks = Object.keys(x).filter(k => x[k] !== undefined), n = ks.length;
        if (n < 16) u8(0x80 | n); else if (n <= 0xFFFF) { u8(0xDE); be(2, n); } else { u8(0xDF); be(4, n); }
        for (const k of ks) { w(k); w(x[k]); }
      } else throw new TypeError(`cannot pack ${typeof x}`);
    };
    w(v);
    return buf.slice(0, o);
  }
  // bin comes back as Uint8Array. 64-bit integers past 2^53 lose precision (none of the board's numbers are that big).
  function mpUnpack(u8) {
    const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength);
    let p = 0, depth = 0;
    const need = n => { if (p + n > u8.length) throw new Error('MessagePack ends early'); };
    const str = n => { need(n); const s = utf8d.decode(u8.subarray(p, p + n)); p += n; return s; };
    const bin = n => { need(n); const b = u8.slice(p, p + n); p += n; return b; };
    const num = (n, signed) => {
      need(n); let v;
      if (n === 1) v = signed ? dv.getInt8(p) : dv.getUint8(p);
      else if (n === 2) v = signed ? dv.getInt16(p) : dv.getUint16(p);
      else if (n === 4) v = signed ? dv.getInt32(p) : dv.getUint32(p);
      else v = Number(signed ? dv.getBigInt64(p) : dv.getBigUint64(p));
      p += n; return v;
    };
    const arr = n => { const a = []; for (let i = 0; i < n; i++) a.push(r()); return a; };
    const map = n => {
      const m = {};
      for (let i = 0; i < n; i++) {
        const k = r();
        if (typeof k !== 'string') throw new Error('MessagePack map key is not a string');
        m[k] = r();
      }
      return m;
    };
    const r = () => {
      if (++depth > 32) throw new Error('MessagePack nested too deep');
      try {
        need(1); const t = u8[p++];
        if (t <= 0x7F) return t;
        if (t >= 0xE0) return t - 256;
        if ((t & 0xF0) === 0x80) return map(t & 0x0F);
        if ((t & 0xF0) === 0x90) return arr(t & 0x0F);
        if ((t & 0xE0) === 0xA0) return str(t & 0x1F);
        switch (t) {
          case 0xC0: return null;
          case 0xC2: return false;
          case 0xC3: return true;
          case 0xC4: return bin(num(1));
          case 0xC5: return bin(num(2));
          case 0xC6: return bin(num(4));
          case 0xCA: { need(4); const v = dv.getFloat32(p); p += 4; return v; }
          case 0xCB: { need(8); const v = dv.getFloat64(p); p += 8; return v; }
          case 0xCC: return num(1);
          case 0xCD: return num(2);
          case 0xCE: return num(4);
          case 0xCF: return num(8);
          case 0xD0: return num(1, true);
          case 0xD1: return num(2, true);
          case 0xD2: return num(4, true);
          case 0xD3: return num(8, true);
          case 0xD9: return str(num(1));
          case 0xDA: return str(num(2));
          case 0xDB: return str(num(4));
          case 0xDC: return arr(num(2));
          case 0xDD: return arr(num(4));
          case 0xDE: return map(num(2));
          case 0xDF: return map(num(4));
        }
        throw new Error(`unsupported MessagePack type 0x${t.toString(16)}`);
      } finally { depth--; }
    };
    const v = r();
    if (p !== u8.length) throw new Error('extra bytes after the value');
    return v;
  }

  // ---------- frames ----------
  function frameEncode(type, seq, body) {
    const raw = new Uint8Array(body.length + 4);
    raw[0] = type; raw[1] = seq & 0xFF; raw.set(body, 2);
    const c = crc16(raw.subarray(0, body.length + 2));
    raw[body.length + 2] = c >> 8; raw[body.length + 3] = c & 0xFF;
    const enc = cobsEncode(raw), out = new Uint8Array(enc.length + 1);
    out.set(enc);   // the last byte stays 0x00
    return out;
  }
  // Splits a byte stream at 0x00. onFrame(type, seq, body) for each good frame; onBad(reason) for the rest.
  class FrameReader {
    constructor(onFrame, onBad, maxFrame = MAX_FRAME) {
      this.onFrame = onFrame; this.onBad = onBad || (() => {});
      this.limit = maxFrame + Math.ceil(maxFrame / 254) + 1;   // COBS adds a byte per 254
      this.buf = new Uint8Array(this.limit); this.n = 0; this.skipping = false; this.bad = 0;
    }
    reset() { this.n = 0; this.skipping = false; }
    feed(u8) {
      for (let i = 0; i < u8.length; i++) {
        const b = u8[i];
        if (b !== 0) {
          if (this.skipping) continue;
          if (this.n >= this.limit) { this.skipping = true; this.bad++; this.onBad('too long'); continue; }
          this.buf[this.n++] = b; continue;
        }
        if (this.skipping) { this.skipping = false; this.n = 0; continue; }
        if (!this.n) continue;
        const raw = this.buf.subarray(0, this.n); this.n = 0;
        let dec;
        try { dec = cobsDecode(raw); } catch (e) { this.bad++; this.onBad('bad COBS'); continue; }
        if (dec.length < 4) { this.bad++; this.onBad('too short'); continue; }
        const L = dec.length;
        if (crc16(dec.subarray(0, L - 2)) !== ((dec[L - 2] << 8) | dec[L - 1])) { this.bad++; this.onBad('bad CRC'); continue; }
        this.onFrame(dec[0], dec[1], dec.subarray(2, L - 2));
      }
    }
  }

  // ---------- client ----------
  class LinkError extends Error {
    constructor(msg, reply) { super(msg); this.name = 'LinkError'; this.reply = reply; }
  }
  // One connection. write(u8) sends bytes and returns a promise; the transport calls receive(u8) with what the board
  // sends and close(reason) when the link drops. Requests go one at a time, each after the last reply (the protocol's
  // flow control), in the order they were asked for. put() alone may have a second file.write in flight (opts.depth).
  class Client {
    constructor(write, opts = {}) {
      this.write = write;
      this.timeoutMs = opts.timeoutMs || 10000;
      this.onEvent = opts.onEvent || (() => {});
      this.onLog = opts.onLog || (() => {});
      this.seq = 0; this.pending = new Map(); this.queue = Promise.resolve(); this.writes = Promise.resolve(); this.closed = null;
      this.hello = null; this.stats = { requests: 0, replies: 0, events: 0, bad: 0, bytesIn: 0, bytesOut: 0, maxPending: 0 };
      this.reader = new FrameReader((t, s, b) => this._frame(t, s, b), why => { this.stats.bad++; this.onLog(`dropped a frame from the board: ${why}`); });
    }
    receive(u8) { this.stats.bytesIn += u8.length; this.reader.feed(u8); }
    close(reason = 'disconnected') {
      if (this.closed) return;
      this.closed = reason;
      for (const p of this.pending.values()) { clearTimeout(p.timer); p.reject(new LinkError(`${p.op}: ${reason}`)); }
      this.pending.clear();
    }
    _frame(type, seq, body) {
      let msg;
      try { msg = mpUnpack(body); } catch (e) { this.stats.bad++; this.onLog(`undecodable frame: ${e.message}`); return; }
      if (type === REPLY) {
        const p = this.pending.get(seq);
        if (!p) { this.onLog(`late reply ${seq} ignored`); return; }
        this.pending.delete(seq); clearTimeout(p.timer); this.stats.replies++;
        p.resolve(msg);
      } else if (type === EVENT) { this.stats.events++; this.onEvent(msg); }
    }
    // request('file.read', {path, at, len}) resolves to the reply. A reply with ok false rejects with LinkError,
    // unless opts.check is false. opts.timeoutMs overrides the default.
    request(op, args = {}, opts = {}) { return this._exclusive(() => this._send(op, args, opts)); }
    // Runs fn when every request asked for before it is done, and holds back the ones after it until fn is done.
    _exclusive(fn) {
      const p = this.queue.then(fn, fn);
      this.queue = p.catch(() => {});
      return p;
    }
    // Sends one request and resolves to its reply. Frames are written whole, one after another, even when two
    // requests are in flight.
    _send(op, args, opts = {}) {
      if (this.closed) return Promise.reject(new LinkError(`${op}: ${this.closed}`));
      this.seq = (this.seq % 255) + 1;
      const seq = this.seq, frame = frameEncode(REQUEST, seq, mpPack({ op, ...args })), ms = opts.timeoutMs || this.timeoutMs;
      return new Promise((resolve, reject) => {
        const timer = setTimeout(() => {
          if (this.pending.get(seq)) { this.pending.delete(seq); reject(new LinkError(`${op}: no reply in ${ms / 1000} s`)); }
        }, ms);
        this.pending.set(seq, { op, timer, reject, resolve: msg => {
          if (opts.check !== false && !msg.ok) reject(new LinkError(`${op}: ${msg.error || 'failed'}`, msg)); else resolve(msg);
        } });
        this.stats.maxPending = Math.max(this.stats.maxPending, this.pending.size);
        this.stats.requests++; this.stats.bytesOut += frame.length;
        const w = this.writes.then(() => this.write(frame));
        this.writes = w.catch(() => {});
        w.catch(e => {
          if (this.pending.get(seq)) { this.pending.delete(seq); clearTimeout(timer); reject(new LinkError(`${op}: ${e.message || e}`)); }
        });
      });
    }

    // ---------- requests ----------
    async start() { this.hello = await this.request('hello'); return this.hello; }
    get chunk() { return (this.hello && this.hello.chunk) || 512; }
    async status() { return (await this.request('status')).status; }
    exec(line) { return this.request('exec', { line }, { timeoutMs: 15000 }); }
    async list(path = '') { return (await this.request('file.list', { path })).entries || []; }
    remove(path) { return this.request('file.delete', { path }); }
    // A file or folder to a new name (file.rename). The board refuses if the new name is taken.
    rename(path, to) { return this.request('file.rename', { path, to }); }
    reboot() { return this.request('reboot'); }
    // Turn the board off (power.off). The reply comes first: {profile (its shutdown blocks run first), usb (on USB the
    // board stays in standby until USB goes or the trigger is pressed), after_ms (when it turns off)}.
    powerOff() { return this.request('power.off'); }
    // The motion stream: hz 1 to 200 starts "imu" events, 0 stops them.
    imuStream(hz) { return this.request('imu.stream', { hz }); }
    // The sensors stream: true starts "sense" events (both buttons, battery, USB, charger) on each change, false stops
    // them. The reply holds the state now: {on, t, trigger, side, mv, pct, usb, charge}.
    senseStream(on) { return this.request('sense.stream', { on: !!on }); }
    // The behaviour engine (main/player.cpp). Each reply holds {on, profile, state, snap} as engine.state does; snap is
    // a trace snapshot (engine/trace.h). A page that is not there, or an event the profile has not, fails.
    engineRun(page) { return this.request('engine.run', { page }); }
    engineStop(page = 'all') { return this.request('engine.stop', { page }); }
    engineEvent(name) { return this.request('engine.event', { name }); }
    engineFire(start) { return this.request('engine.fire', { start: +start }); }   // one start block, by its place in main.starts
    engineButton(button, down) { return this.request('engine.button', { button, down: !!down }); }   // 'trigger' or 'side'
    engineSet(v, value) { return this.request('engine.set', { var: v, value: +value }); }
    engineState() { return this.request('engine.state'); }
    engineReload() { return this.request('engine.reload', {}, { timeoutMs: 30000 }); }
    // The trace: true starts "trace" events {t, rec: [records], drop, snap} (at most 10 a second, a snapshot only
    // when something changed); the reply holds {on, t, profile, snap}.
    traceStream(on) { return this.request('trace.stream', { on: !!on }); }
    // Whole file to the board: chunks to <path>.part, then a commit with the size and CRC-32. The old file stays if
    // anything goes wrong. progress(sent, total) after each chunk's reply. opts.depth 2 sends the next chunk before the
    // last reply is back, so the radio works while the board writes flash: the board handles requests in order from a
    // 20 KB receive buffer, which holds two (components/link/README.md).
    put(path, data, progress, opts = {}) {
      if (typeof data === 'string') data = utf8.encode(data);
      const depth = Math.max(1, Math.min(2, opts.depth | 0 || 1));
      return this._exclusive(async () => {
        const waiting = [];
        let at = 0, err = null;
        const settle = async () => {
          const r = await waiting.shift().catch(e => ({ ok: false, error: e.message.replace(/^file\.write: /, ''), thrown: e }));
          if (!r.ok && !err) err = r.thrown || new LinkError(`file.write: ${r.error || 'failed'}`, r);
          if (progress && !err) progress(Math.min(at, data.length), data.length);
        };
        do {
          const piece = data.subarray(at, at + this.chunk);
          waiting.push(this._send('file.write', { path, at, data: piece }, { check: false }));
          at += piece.length;
          while (waiting.length >= depth || (at >= data.length && waiting.length)) await settle();
        } while (!err && at < data.length);
        while (waiting.length) await settle();
        if (err) throw err;
        return this._send('file.commit', { path, size: data.length, crc32: crc32(data) });
      });
    }
    async get(path, progress) {
      const parts = []; let got = 0;
      for (;;) {
        const r = await this.request('file.read', { path, at: got, len: this.chunk });
        const d = r.data instanceof Uint8Array ? r.data : utf8.encode(r.data || '');
        if (d.length) { parts.push(d); got += d.length; }
        if (progress) progress(got, r.size || got);
        if (r.eof || !d.length) break;
      }
      const out = new Uint8Array(got); let o = 0;
      for (const d of parts) { out.set(d, o); o += d.length; }
      return out;
    }
    async getText(path) { return utf8d.decode(await this.get(path)); }
    // The size and CRC-32 of a file on the board (file.stat): {size, crc32, dir}. null if there is no such file;
    // undefined if the board's firmware has no file.stat (older than 2026-12-15).
    async stat(path) {
      const r = await this.request('file.stat', { path }, { check: false, timeoutMs: 20000 });
      if (r.ok) return { size: r.size, crc32: r.crc32 >>> 0, dir: !!r.dir };
      if (/no such file/.test(r.error || '')) return null;
      if (/unknown op/.test(r.error || '')) return undefined;
      throw new LinkError(`file.stat: ${r.error || 'failed'}`, r);
    }
    // put(), unless the board already has the same bytes there. Resolves to true if it sent the file.
    async putIfChanged(path, data, progress, opts) {
      if (typeof data === 'string') data = utf8.encode(data);
      const st = await this.stat(path);
      if (st && st.size === data.length && st.crc32 === crc32(data)) return false;
      await this.put(path, data, progress, opts);
      return true;
    }
  }

  return { REQUEST, REPLY, EVENT, MAX_FRAME, crc16, crc32, cobsEncode, cobsDecode, mpPack, mpUnpack, frameEncode, FrameReader, Client, LinkError };
});
