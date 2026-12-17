// Tests web/link.js: the shared vectors (firmware/test/host/link_vectors.json, also checked by the C++ host tests and
// nerf_link.py --selftest), then the client against a fake board.
//
//   node web/test/link_test.js          (any Node 18 or later; tools/web_engine.py finds the one in emsdk)
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('../link.js');

const VECTORS = path.join(__dirname, '..', '..', 'firmware', 'test', 'host', 'link_vectors.json');
let fails = 0, checks = 0;
function check(cond, msg) { checks++; if (!cond) { fails++; console.log('  FAIL', msg); } }
const hex = u8 => Buffer.from(u8).toString('hex');
const unhex = s => new Uint8Array(Buffer.from(s, 'hex'));
function same(a, b) {
  if (a instanceof Uint8Array && b instanceof Uint8Array) return a.length === b.length && a.every((x, i) => x === b[i]);
  if (Array.isArray(a)) return Array.isArray(b) && a.length === b.length && a.every((x, i) => same(x, b[i]));
  if (a && typeof a === 'object') {
    if (!b || typeof b !== 'object' || Array.isArray(b)) return false;
    const ka = Object.keys(a), kb = Object.keys(b);
    return ka.length === kb.length && ka.every(k => same(a[k], b[k]));
  }
  return Object.is(a, b) || a === b;
}

function codecTests() {
  const enc = new TextEncoder();
  check(L.crc16(enc.encode('123456789')) === 0x29B1, 'crc16 check value');
  check(L.crc32(enc.encode('123456789')) === 0xCBF43926, 'crc32 check value');
  for (const [raw, want] of [['00', '0101'], ['0000', '010101'], ['001100', '01021101'], ['11220033', '0311220233'], ['', '01']])
    check(hex(L.cobsEncode(unhex(raw))) === want, `cobs ${raw}`);
  for (const n of [1, 253, 254, 255, 508, 1000, 9000]) {
    const d = Uint8Array.from({ length: n }, (_, i) => (i % 7 ? i & 0xFF : 0));
    check(same(L.cobsDecode(L.cobsEncode(d)), d), `cobs round trip ${n}`);
  }
  let threw = false; try { L.cobsDecode(unhex('0500')); } catch (e) { threw = true; }
  check(threw, 'cobs rejects a zero inside a block');

  // MessagePack: known encodings (the same as test_link.cpp) and edge cases.
  check(hex(L.mpPack({ a: 1 })) === '81a16101', 'msgpack {a:1}');
  check(hex(L.mpPack([-1, -33, 128, 0.5])) === '94ffd0dfcc80cb3fe0000000000000', 'msgpack mixed numbers');
  const vals = [0, 127, 128, 255, 256, 65535, 65536, 2 ** 32 - 1, 2 ** 32, 2 ** 53, -1, -32, -33, -128, -129, -32768, -32769, -(2 ** 31), -(2 ** 31) - 1, -(2 ** 53),
    0.1, -2.5, 1e300, Infinity, '', 'x'.repeat(31), 'x'.repeat(32), 'x'.repeat(255), 'x'.repeat(256), 'é€😀', 'y'.repeat(70000),
    new Uint8Array(0), new Uint8Array(255), new Uint8Array(256), new Uint8Array(70000), [], Array(15).fill(1), Array(16).fill(2), Array(70000).fill(0),
    {}, Object.fromEntries(Array.from({ length: 15 }, (_, i) => ['k' + i, i])), Object.fromEntries(Array.from({ length: 16 }, (_, i) => ['k' + i, [i]])),
    null, true, false, { nested: { deeper: [1, { z: new Uint8Array([0, 1, 2]) }] } }];
  for (const v of vals) {
    let back; try { back = L.mpUnpack(L.mpPack(v)); } catch (e) { back = e; }
    const label = typeof v === 'string' ? `string(${v.length})` : v instanceof Uint8Array ? `bin(${v.length})` : Array.isArray(v) ? `array(${v.length})` : JSON.stringify(v);
    check(same(back, v), `msgpack round trip ${label}`);
  }
  check(Object.is(L.mpUnpack(L.mpPack(-0)), 0), 'msgpack -0 is 0');
  check(Number.isNaN(L.mpUnpack(L.mpPack(NaN))), 'msgpack NaN');
  for (const [bad, why] of [['81', 'ends early'], ['0101', 'extra bytes'], ['8101c0', 'key is not a string'], ['c1', 'unsupported'], ['d4', 'unsupported'], ['a5616263', 'ends early'],
    ['91'.repeat(40) + 'c0', 'nested too deep']]) {
    let msg = ''; try { L.mpUnpack(unhex(bad)); } catch (e) { msg = e.message; }
    check(msg.includes(why), `msgpack rejects ${bad.slice(0, 12)}: "${msg}"`);
  }

  // Shared vectors.
  const doc = JSON.parse(fs.readFileSync(VECTORS, 'utf8'));
  for (const v of doc.vectors) {
    const obj = JSON.parse(v.json), mp = L.mpPack(obj);
    check(hex(mp) === v.msgpack, `vector ${v.name}: msgpack`);
    const type = v.type || L.REQUEST;
    check(hex(L.frameEncode(type, v.seq, mp)) === v.frame, `vector ${v.name}: frame`);
    const got = []; new L.FrameReader((t, s, b) => got.push([t, s, L.mpUnpack(b)])).feed(unhex(v.frame));
    check(got.length === 1 && got[0][0] === type && got[0][1] === v.seq && same(got[0][2], obj), `vector ${v.name}: decode`);
  }
  // Every frame in one stream, cut into pieces of every size.
  const stream = unhex(doc.vectors.map(v => v.frame).join(''));
  for (let cut = 1; cut <= stream.length; cut++) {
    let n = 0, bad = 0; const r = new L.FrameReader(() => n++, () => bad++);
    for (let i = 0; i < stream.length; i += cut) r.feed(stream.subarray(i, i + cut));
    if (n !== doc.vectors.length || bad) { check(false, `stream cut ${cut}: ${n} frames, ${bad} bad`); break; }
  }
  checks++;
  // Damage: a flipped bit, a missing byte, garbage and an overlong frame are dropped, and the next frame still reads.
  const good = unhex(doc.vectors[0].frame);
  for (const [name, junk, why] of [
    ['flipped bit', (() => { const f = good.slice(); f[5] ^= 0x10; return f; })(), 'bad CRC'],
    ['missing byte', Uint8Array.from([...good.subarray(0, 4), ...good.subarray(5)]), ''],
    ['two bytes', unhex('03010200'), 'too short'],
    ['overlong', new Uint8Array(L.MAX_FRAME + 200).fill(7), 'too long']]) {
    const seen = [], whys = []; const r = new L.FrameReader((t, s) => seen.push(s), w => whys.push(w));
    r.feed(junk); if (junk[junk.length - 1] !== 0) r.feed(unhex('00')); r.feed(good);
    check(seen.length === 1 && seen[0] === doc.vectors[0].seq && whys.length === 1 && (!why || whys[0] === why), `${name} dropped (${whys.join(', ')}), next frame read`);
  }
  console.log(`codec: ${doc.vectors.length} vectors`);
}

// ---------- a fake board ----------
// Enough of the firmware's requests to test the client: hello, exec, file.write/commit/read/list/delete, and an
// event sent before each reply. Replies come back cut into MTU-sized notifications, asynchronously.
function fakeBoard(opts = {}) {
  const files = new Map(), parts = new Map();
  const b = { files, parts, client: null, requests: [], mtu: opts.mtu || 185, chunk: opts.chunk || 4096, silent: false, inFlight: 0, maxInFlight: 0,
    sense: { trigger: false, side: false, mv: 3880, usb: false, charge: 'no_usb' }, senseOn: false };
  const senseBody = () => ({ t: 1000, ...b.sense, pct: Math.max(0, Math.min(100, Math.floor((b.sense.mv - 3300) * 100 / 850))) });
  // The sensors stream: a change sends an event, as the firmware does.
  b.setSense = ch => { Object.assign(b.sense, ch); if (b.senseOn) send(L.EVENT, 0, { ev: 'sense', ...senseBody() }); };
  const send = (type, seq, obj) => {
    const f = L.frameEncode(type, seq, L.mpPack(obj));
    for (let i = 0; i < f.length; i += b.mtu - 3) { const piece = f.slice(i, i + b.mtu - 3); setTimeout(() => b.client.receive(piece), 0); }
  };
  const handle = (seq, req) => {
    b.requests.push(req);
    const reply = r => { b.inFlight--; send(L.REPLY, seq, r); };
    b.inFlight++; b.maxInFlight = Math.max(b.maxInFlight, b.inFlight);
    if (b.silent) { b.inFlight--; return; }
    send(L.EVENT, 0, { ev: 'tick', n: b.requests.length });
    const p = req.path;
    switch (req.op) {
      case 'hello': return reply({ ok: true, fw: 'fake', proto: 1, max_frame: 8192, chunk: b.chunk, mtu: b.mtu, transport: 'fake' });
      case 'exec': return setTimeout(() => reply({ ok: true, result: 'PASS', text: `ran ${req.line}`, truncated: false }), 5);
      case 'sense.stream': b.senseOn = !!req.on; return reply({ ok: true, on: b.senseOn, ...senseBody() });
      case 'file.write': {
        if (b.failAt != null && req.at >= b.failAt) return reply({ ok: false, error: 'write: disk full' });
        const cur = parts.get(p) || new Uint8Array(0);
        if (req.at !== 0 && req.at !== cur.length) return reply({ ok: false, error: `write at ${req.at}, but ${p}.part has ${cur.length} bytes: start again at 0` });
        const base = req.at === 0 ? new Uint8Array(0) : cur, n = new Uint8Array(base.length + req.data.length);
        n.set(base); n.set(req.data, base.length); parts.set(p, n);
        return reply({ ok: true, size: n.length });
      }
      case 'file.commit': {
        const d = parts.get(p);
        if (!d || d.length !== req.size || L.crc32(d) !== req.crc32) return reply({ ok: false, error: 'check failed: the old file is kept' });
        files.set(p, d); parts.delete(p); return reply({ ok: true, size: d.length });
      }
      case 'file.read': {
        const d = files.get(p); if (!d) return reply({ ok: false, error: `read ${p}: no such file` });
        const data = d.slice(req.at, req.at + req.len);
        return reply({ ok: true, data, size: d.length, eof: req.at + data.length >= d.length });
      }
      case 'file.list': return reply({ ok: true, entries: [...files.keys()].map(name => ({ name, size: files.get(name).length, dir: false })) });
      case 'file.delete': return reply(files.delete(p) ? { ok: true } : { ok: false, error: `delete ${p}: no such file` });
      case 'file.stat': {
        if (b.noStat) break;
        const d = files.get(p); if (!d) return reply({ ok: false, error: `stat /${p}: no such file` });
        return reply({ ok: true, size: d.length, crc32: L.crc32(d) });
      }
      case 'file.rename': {
        if (!files.has(p)) return reply({ ok: false, error: `rename ${p}: no such file` });
        if (files.has(req.to)) return reply({ ok: false, error: `rename: ${req.to} already exists` });
        files.set(req.to, files.get(p)); files.delete(p); return reply({ ok: true });
      }
    }
    reply({ ok: false, error: `unknown op: ${req.op}` });
  };
  const reader = new L.FrameReader((t, s, body) => { if (t === L.REQUEST) handle(s, L.mpUnpack(body)); });
  b.write = async u8 => {   // the page writes in pieces of up to MTU - 3, like ble.js
    if (u8.length > b.mtu - 3) throw new Error(`write of ${u8.length} bytes, more than MTU - 3`);
    b.written = (b.written || 0) + u8.length;
    await new Promise(r => setTimeout(r, 0)); reader.feed(u8);
  };
  return b;
}
function connect(board, opts = {}) {
  const events = [];
  // Like ble.js: 20-byte writes until hello reports the MTU.
  let size = 20;
  const c = new L.Client(async frame => { for (let i = 0; i < frame.length; i += size) await board.write(frame.subarray(i, i + size)); },
    { onEvent: e => events.push(e), timeoutMs: opts.timeoutMs || 2000 });
  board.client = c; c.events = events; c.setWriteSize = n => { size = n; };
  return c;
}

async function clientTests() {
  const board = fakeBoard(), c = connect(board);
  const h = await c.start();
  check(h.fw === 'fake' && c.chunk === 4096, 'hello');
  c.setWriteSize(board.mtu - 3);

  // Requests asked for together still go one at a time, in order.
  const lines = Array.from({ length: 12 }, (_, i) => `cmd ${i}`);
  const outs = await Promise.all(lines.map(l => c.exec(l)));
  check(outs.every((o, i) => o.text === `ran ${lines[i]}`), 'parallel requests get their own replies');
  check(board.maxInFlight === 1, `one request at a time (max ${board.maxInFlight} in flight)`);
  check(c.events.length === 13 && c.events[12].n === 13, `events arrive between replies (${c.events.length})`);

  // Files: sizes around the chunk, binary with zeros, an empty file.
  for (const n of [0, 1, 4095, 4096, 4097, 20303]) {
    const data = Uint8Array.from({ length: n }, (_, i) => (i * 31 + 7) & 0xFF), seen = [];
    const r = await c.put(`dir/f${n}.bin`, data, (a, t) => seen.push([a, t]));
    check(r.ok && r.size === n && seen.length === Math.max(1, Math.ceil(n / 4096)) && seen[seen.length - 1][0] === n, `put ${n} bytes`);
    const back = await c.get(`dir/f${n}.bin`);
    check(same(back, data), `get ${n} bytes back`);
  }
  check((await c.put('t.json', '{"é":1}\n')).ok && (await c.getText('t.json')) === '{"é":1}\n', 'put and get text');
  const ls = await c.list('');
  check(ls.length === 7 && ls.some(e => e.name === 'dir/f20303.bin' && e.size === 20303), 'list');

  // Two chunks in flight: the same bytes arrive, the client never has more than 2 waiting, and other requests wait.
  for (const n of [0, 4096, 4097, 3 * 4096 + 5, 20303]) {
    c.stats.maxPending = 0;
    const data = Uint8Array.from({ length: n }, (_, i) => (i * 13 + 1) & 0xFF), seen = [];
    const [r, other] = await Promise.all([c.put(`p/f${n}.bin`, data, (a, t) => seen.push(a), { depth: 2 }), c.exec('meanwhile')]);
    check(r.ok && same(board.files.get(`p/f${n}.bin`), data) && seen[seen.length - 1] === n && other.text === 'ran meanwhile', `put ${n} bytes with 2 in flight`);
    check(c.stats.maxPending === (n > 4096 ? 2 : 1), `at most 2 requests waiting (${c.stats.maxPending}) for ${n} bytes`);
  }
  // A chunk the board refuses: the put fails with its error, nothing is committed, and the link carries on.
  board.failAt = 8192;
  let perr = null; try { await c.put('p/fail.bin', new Uint8Array(20000), null, { depth: 2 }); } catch (e) { perr = e; }
  board.failAt = null;
  check(perr instanceof L.LinkError && /disk full/.test(perr.message) && !board.files.has('p/fail.bin'), `a refused chunk fails the put (${perr && perr.message})`);
  check((await c.exec('after fail')).text === 'ran after fail', 'the next request after a failed put works');

  // Rename: a new name, never over a file that is there.
  check((await c.rename('p/f0.bin', 'p/zero.bin')).ok && board.files.has('p/zero.bin') && !board.files.has('p/f0.bin'), 'rename');
  let rerr = null; try { await c.rename('p/zero.bin', 'p/f4096.bin'); } catch (e) { rerr = e; }
  check(rerr && /already exists/.test(rerr.message) && board.files.has('p/zero.bin'), 'rename refuses to replace a file');
  for (const k of [...board.files.keys()]) if (k.startsWith('p/')) board.files.delete(k);

  // file.stat: size and CRC-32; null for no file; putIfChanged sends only what differs.
  const sd = Uint8Array.from({ length: 5000 }, (_, i) => (i * 7) & 0xFF);
  check((await c.stat('s/a.wav')) === null, 'stat of a missing file is null');
  check((await c.putIfChanged('s/a.wav', sd)) === true && same(board.files.get('s/a.wav'), sd), 'putIfChanged sends a new file');
  const st0 = await c.stat('s/a.wav');
  check(st0 && st0.size === 5000 && st0.crc32 === L.crc32(sd), `stat gives size and CRC-32 (${JSON.stringify(st0)})`);
  const nw = board.requests.filter(r => r.op === 'file.write').length;
  check((await c.putIfChanged('s/a.wav', sd)) === false && board.requests.filter(r => r.op === 'file.write').length === nw, 'putIfChanged leaves an unchanged file');
  const sd2 = sd.slice(); sd2[100] ^= 1;
  check((await c.putIfChanged('s/a.wav', sd2)) === true && same(board.files.get('s/a.wav'), sd2), 'putIfChanged sends a changed file');
  board.noStat = true;
  check((await c.stat('s/a.wav')) === undefined && (await c.putIfChanged('s/a.wav', sd2)) === true, 'older firmware with no file.stat: undefined, and the file is sent');
  board.noStat = false; board.files.delete('s/a.wav');

  // Errors come back as LinkError with the board's message, and the client carries on.
  let err = null; try { await c.request('file.read', { path: 'nope', at: 0, len: 10 }); } catch (e) { err = e; }
  check(err instanceof L.LinkError && /no such file/.test(err.message) && err.reply && err.reply.ok === false, 'a failed request rejects with the board\'s error');
  check((await c.request('file.read', { path: 'nope', at: 0, len: 10 }, { check: false })).ok === false, 'check: false resolves a failed reply');
  err = null; try { await c.request('file.write', { path: 'x', at: 5, data: new Uint8Array(1) }); } catch (e) { err = e; }
  check(err && /start again at 0/.test(err.message), 'write at the wrong offset is refused');
  check((await c.remove('t.json')).ok && !board.files.has('t.json'), 'delete');

  // A board that stops answering: the request times out and the next one still works.
  const slow = fakeBoard(); const c3 = connect(slow, { timeoutMs: 150 }); await c3.start();
  slow.silent = true;
  err = null; const t0 = Date.now(); try { await c3.request('exec', { line: 'x' }); } catch (e) { err = e; }
  check(err && /no reply in 0.15 s/.test(err.message) && Date.now() - t0 < 1000, `timeout (${err && err.message})`);
  slow.silent = false;
  check((await c3.exec('y')).text === 'ran y', 'the next request after a timeout works');

  // Disconnect: the request waiting rejects, and later ones fail at once.
  slow.silent = true;
  const waiting = c3.exec('z'); setTimeout(() => c3.close('the board disconnected'), 20);
  err = null; try { await waiting; } catch (e) { err = e; }
  check(err && /exec: the board disconnected/.test(err.message), 'close rejects the waiting request');
  err = null; try { await c3.status(); } catch (e) { err = e; }
  check(err && /status: the board disconnected/.test(err.message), 'requests after close fail');

  // A transport write that fails rejects the request.
  const c4 = new L.Client(() => Promise.reject(new Error('GATT operation failed')), { timeoutMs: 500 });
  err = null; try { await c4.request('hello'); } catch (e) { err = e; }
  check(err && /hello: GATT operation failed/.test(err.message), 'a failed write rejects the request');

  // The sensors stream: the reply has the state now, then each change comes as an event, until it is stopped.
  const st = await c.senseStream(true);
  check(st.on === true && st.trigger === false && st.mv === 3880 && st.pct === 68 && st.charge === 'no_usb', 'sense.stream replies with the state');
  const before = c.events.length;
  board.setSense({ trigger: true }); board.setSense({ trigger: false, usb: true, charge: 'charging' });
  await c.exec('flush');
  const senses = c.events.slice(before).filter(e => e.ev === 'sense');
  check(senses.length === 2 && senses[0].trigger === true && senses[1].usb === true && senses[1].charge === 'charging' && !('ok' in senses[0]),
    `sense events on each change, without "ok" (${senses.length})`);
  check((await c.senseStream(false)).on === false, 'sense.stream stops');
  const n0 = c.events.filter(e => e.ev === 'sense').length; board.setSense({ side: true }); await c.exec('flush');
  check(c.events.filter(e => e.ev === 'sense').length === n0, 'no sense events after it stops');

  // Damaged bytes from the board are counted and do not stop the link.
  c.receive(Uint8Array.from([5, 1, 2, 3, 4, 5, 0]));
  check(c.stats.bad === 1 && (await c.exec('after')).text === 'ran after', 'a damaged frame from the board is dropped');
  console.log(`client: ${board.requests.length} requests to the fake board, ${board.written} bytes written`);
}

(async () => {
  codecTests();
  await clientTests();
  console.log(fails ? `link_test: ${fails} of ${checks} checks FAILED` : `link_test: ok (${checks} checks)`);
  process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
