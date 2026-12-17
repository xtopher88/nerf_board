// The connected board, for index.html: connect over Bluetooth (ble.js), show its status, send the profile, browse its
// drive and run test commands. Uses the page's helpers ($, h, toast, download, logSys) and its profile and sounds (P,
// Snd, soundRefs, setProfile, setBoardConfig, importFiles, stripComments) and format.js (withActiveProfile, withSoundVolume). The simulator works the same with or
// without a board.
'use strict';
const BD = { board: null, status: null, config: null, cwd: '', busy: false, timer: 0, hist: [], histAt: 0 };
const kb = n => n < 1024 ? `${n} B` : n < 1048576 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1048576).toFixed(2)} MB`;
const UP_BPS = 11000;   // measured upload speed over Bluetooth, for the time estimates (components/link/README.md)
const profileFolder = () => profileKey();   // index.html: the profile's name as a folder name

function bdLog(msg, cls = '') {
  const out = $('#bdOut');
  out.append(h('div', { class: cls }, msg));
  while (out.childElementCount > 400) out.firstElementChild.remove();
  out.scrollTop = out.scrollHeight;
}
function bdProgress(msg) { $('#bdProgress').textContent = msg || ''; }
async function bdBusy(label, fn) {
  if (BD.busy) { toast('Wait for the board to finish'); return; }
  BD.busy = true; document.querySelectorAll('.bdAct').forEach(b => { b.disabled = true; });
  try { return await fn(); } catch (e) { toast(`${label}: ${e.message}`); bdLog(`${label}: ${e.message}`, 'err'); }
  finally { BD.busy = false; document.querySelectorAll('.bdAct').forEach(b => { b.disabled = false; }); bdProgress(''); }
}

// ---------- connect ----------
async function bdConnect() {
  if (BD.board) { BD.board.disconnect(); return; }
  if (!NerfBle.supported()) { toast(NerfBle.whyNot()); return; }
  $('#boardBtn').textContent = 'Connecting…';
  try {
    BD.board = await NerfBle.connect({
      onDisconnect: bdGone,
      onEvent: ev => ev.ev === 'imu' ? onBoardImu(ev) : ev.ev === 'trace' ? bdTrace(ev) : logSys(`board: ${JSON.stringify(ev)}`),
      onLog: m => bdLog(m, 'muted'),
    });
  } catch (e) {
    $('#boardBtn').textContent = 'Connect board';
    if (!/cancel/i.test(e.message)) toast(`Bluetooth: ${e.message}`);   // not when the chooser was closed
    bdLog(`connect: ${e.name}: ${e.message}`, 'muted');
    return;
  }
  const hl = BD.board.hello;
  $('#boardBtn').textContent = `Disconnect ${BD.board.name}`; $('#boardBtn').classList.add('on');
  $('#sendBtn').hidden = false; $('#boardPanel').hidden = false; $('#boardPanel').open = true;
  $('#bdName').textContent = `${BD.board.name}, firmware ${hl.fw}`;
  logSys(`connected to ${BD.board.name}`);
  BD.cwd = ''; BD.config = null; BD.configRead = false;
  await bdRefresh();
  await bdReadConfig();
  bdCheckSounds();
  if (ED.blocks) ED.blocks.boardChanged();
  bdButtonsUi();
  BD.timer = setInterval(() => { if (!BD.busy && $('#boardPanel').open && !document.hidden) bdRefresh(); }, 5000);
  // Motion from the board's own sensor, unless a phone or a recording is in use.
  if (M.src === 'synth') { setSource('board'); toast(`Motion now comes from ${BD.board.name}'s sensor. Motion source: Simulated to go back`); }
}
function bdGone() {
  const name = BD.board ? BD.board.name : 'the board';
  BD.board = null; BD.snd = null; BD.tracing = false; clearInterval(BD.timer); clearTimeout(BD.liveT);
  if (ED.blocks) ED.blocks.boardChanged();
  bdButtonsUi();
  if (M.src === 'board') setSource('synth');
  $('#boardBtn').textContent = 'Connect board'; $('#boardBtn').classList.remove('on');
  $('#sendBtn').hidden = true; $('#boardPanel').hidden = true;
  logSys(`${name} disconnected`); toast(`${name} disconnected`);
}

// ---------- status ----------
async function bdRefresh() {
  if (!BD.board) return;
  try { BD.status = await BD.board.client.status(); } catch (e) { bdLog(`status: ${e.message}`, 'err'); return; }
  const s = BD.status, pw = s.power || {}, ln = s.link || {}, st = s.storage || {}, im = s.imu || {}, fails = Object.entries(s.init || {}).filter(([, v]) => v !== 'ok');
  const stat = (k, v, title) => h('div', { class: 'stat', title }, h('span', { class: 'k' }, k), h('b', {}, v));
  const charge = pw.usb ? (pw.charging ? 'charging' : pw.charge === 'charged' ? 'charged' : 'USB') : 'on battery';
  $('#bdStats').replaceChildren(
    stat('Battery', pw.vbat_mv ? `${(pw.vbat_mv / 1000).toFixed(2)} V${pw.battery && pw.battery !== 'ok' ? ` (${pw.battery})` : ''}, ${charge}` : '–', `battery: ${pw.battery || '?'}`),
    stat('Profile', BD.config ? BD.config.profile || '(none)' : BD.configRead ? 'no config.json' : '…', 'config.json "profile"'),
    stat('Drive', st.owner === 'pc' ? 'the PC has it' : st.owner || '–', `${kb(st.free || 0)} free of ${kb(st.total || 0)}. While the page reads or writes files, the PC sees no drive, until 3 s after the last file request`),
    stat('Pitch, roll', im.ok ? `${Math.round(im.pitch)}°, ${Math.round(im.roll)}°` : '–'),
    stat('Link', `MTU ${ln.mtu}, ${ln.phy || '?'}, ${ln.interval_ms} ms`, `requests ${ln.requests}, errors ${ln.errors}, bad frames ${ln.bad_frames}`),
    stat('Modules', fails.length ? fails.map(([k, v]) => `${k}: ${v}`).join(', ') : 'all started', fails.length ? '' : Object.keys(s.init || {}).join(', ')));
}
async function bdReadConfig() {
  try {
    const text = await BD.board.client.getText('config.json');
    BD.config = JSON.parse(stripComments(text));
  } catch (e) { BD.config = null; bdLog(`config.json: ${e.message}`, 'muted'); }
  BD.configRead = true;
  bdShowVolume(bdSavedVolume());
  bdRefresh();
  bdList();
}

// ---------- send the profile ----------
// withActiveProfile (setting "profile" in config.json, keeping its comments) is in format.js, shared with phone.html.
// Every sound the profile names goes with it, to profiles/<name>/: a loaded file as the board plays it best (mono 22050 Hz
// IMA ADPCM or 16-bit WAV, as the Sounds tab says, converted by sound.js), and for a name with no file, the simulator's
// placeholder rendered to WAV, if the board has no file of that name yet. A file already on the board with the same size
// and CRC-32 (file.stat) is skipped. A placeholder the board has in the other format counts as a placeholder too.
async function bdSoundFiles(dir) {
  const out = [];
  for (const name of soundRefs().keys()) {
    const f = Snd.files.get(name.toLowerCase());
    if (f) {
      if (!f.board) {
        try { f.board = await BfxSound.toBoard(f.data); }
        catch (e) { f.board = f.data; bdLog(`${f.name}: could not be converted (${e.message}), sent as it is`, 'err'); }
      }
      out.push({ name, path: `${dir}/${f.name}`, data: f.board, kind: 'file' });
    } else out.push({ name, path: `${dir}/${name}`, data: BfxSound.placeholderWav(name), alt: BfxSound.placeholderWav(name, BfxSound.getFormat() === 'pcm' ? 'adpcm' : 'pcm'), kind: 'placeholder' });
  }
  return out;
}
const sameFile = (st, data) => !!st && !st.dir && st.size === data.length && st.crc32 === crc32(data);
async function bdSendProfile() {
  if (!BD.board) return;
  const folder = profileFolder(), dir = `profiles/${folder}`, enc = new TextEncoder(), c = BD.board.client;
  const makeActive = $('#bdActive').checked;
  await bdBusy('Send', async () => {
    bdProgress('Converting sounds…');
    const sounds = await bdSoundFiles(dir);
    const prof = { name: 'profile.json', path: `${dir}/profile.json`, data: enc.encode(JSON.stringify(P, null, 2) + '\n'), kind: 'profile' };
    // What is on the board already. undefined: firmware with no file.stat, so everything goes.
    for (const [i, f] of [...sounds, prof].entries()) { bdProgress(`Checking the board (${i + 1} of ${sounds.length + 1})…`); f.st = await c.stat(f.path); }
    const kept = sounds.filter(f => f.kind === 'placeholder' && f.st && !sameFile(f.st, f.data) && !sameFile(f.st, f.alt));   // a real sound on the board
    const ph = sounds.filter(f => f.kind === 'placeholder' && !kept.includes(f));
    let phSend = false;
    if (ph.some(f => !sameFile(f.st, f.data))) {
      const names = ph.map(f => f.name);
      phSend = confirm(`${names.length} sound${names.length > 1 ? 's have' : ' has'} no file in this page: ${names.slice(0, 8).join(', ')}${names.length > 8 ? ' …' : ''}.\n\n`
        + 'Send the made-up placeholder sounds the simulator plays for them, so the profile makes sound on the board? '
        + 'Load your own sounds later and Send again to replace them.\n\nOK sends the placeholders; Cancel leaves them out.');
    }
    const all = [...sounds.filter(f => f.kind === 'file' || (phSend && ph.includes(f))), prof];   // profile.json last: the board reloads on it
    const todo = all.filter(f => !sameFile(f.st, f.data)), same = all.length - todo.length;
    const total = todo.reduce((s, f) => s + f.data.length, 0), secs = Math.round(total / UP_BPS);
    bdProgress('');
    if (secs > 20 && !confirm(`${todo.length} files, ${kb(total)}: about ${secs} s over Bluetooth. Copying through the USB drive is faster.\n\nSend over Bluetooth anyway?`)) return;
    const t0 = performance.now(); let done = 0;
    for (const f of todo) {
      await c.put(f.path, f.data, a => bdProgress(`Sending ${f.path.split('/').pop()}: ${Math.round((done + a) / Math.max(1, total) * 100)} %`));
      done += f.data.length;
      bdLog(`sent ${f.path} (${kb(f.data.length)})${f.kind === 'placeholder' ? ', a placeholder' : ''}`);
    }
    let note = '';
    if (makeActive && (!BD.config || BD.config.profile !== folder)) {
      let text = null;
      try { text = await c.getText('config.json'); } catch (e) { /* no config.json yet: a new one */ }
      await c.put('config.json', withActiveProfile(text, folder));
      note = ', and made it the active profile';
    }
    const s = (performance.now() - t0) / 1000, phNew = ph.filter(f => !sameFile(f.st, f.data)).length, left = phSend ? 0 : phNew;
    const parts = [`Sent "${P.name}" to ${dir}: ${todo.length} file${todo.length === 1 ? '' : 's'} in ${s.toFixed(1)} s${note}`];
    if (same) parts.push(`${same} unchanged`);
    if (phSend && phNew) parts.push(`${phNew} placeholder sound${phNew > 1 ? 's' : ''}`);
    if (kept.length) parts.push(`kept the board's own ${kept.map(f => f.name).join(', ')}`);
    if (left) parts.push(`${left} sound${left > 1 ? 's have' : ' has'} no file and ${left > 1 ? 'were' : 'was'} not sent`);
    toast(parts.join('. '));
    bdLog(`${parts.join('; ')} (${kb(total)}${s > 0.5 ? `, ${kb(Math.round(total / s))}/s` : ''})`);
    BD.snd = null;
    await bdReadConfig();
  });
  bdCheckSounds();
}
// Which of the profile's sounds are on the board, for the Sounds tab: 'same' (what Send would send is there), 'differs',
// 'missing', or 'unknown' (firmware with no file.stat). Keyed by the sound's name, lower case.
async function bdCheckSounds() {
  if (!BD.board || BD.busy || BD.checking) return;
  const dir = `profiles/${profileFolder()}`, want = [...soundRefs().keys()].join('|') + '@' + dir;
  BD.checking = true;
  try {
    const out = new Map();
    for (const f of await bdSoundFiles(dir)) {
      if (!BD.board) return;
      const st = await BD.board.client.stat(f.path);
      out.set(f.name.toLowerCase(), st === undefined ? 'unknown' : !st ? 'missing' : sameFile(st, f.data) || (f.alt && sameFile(st, f.alt)) ? (f.kind === 'placeholder' ? 'placeholder' : 'same') : f.kind === 'placeholder' ? 'board' : 'differs');
    }
    BD.snd = { key: want, dir, map: out };
  } catch (e) { bdLog(`sounds on the board: ${e.message}`, 'err'); BD.snd = { key: want, dir, map: new Map(), error: e.message }; }
  finally { BD.checking = false; }
  if (ED.tab === 'sounds') renderEditor();
}
// The Sounds tab's Board column. Starts a check when the profile's sounds changed since the last one.
function bdSoundState(name) {
  if (!BD.board) return null;
  const want = [...soundRefs().keys()].join('|') + '@' + `profiles/${profileFolder()}`;
  if (!BD.snd || BD.snd.key !== want) { if (!BD.checking) setTimeout(bdCheckSounds); return 'checking'; }
  return BD.snd.map.get(name.toLowerCase()) || 'checking';
}

// The board's config.json and active profile, with the profile's sounds, into the page.
async function bdOpenBoardProfile() {
  if (!BD.board) return;
  await bdBusy('Open', async () => {
    const c = BD.board.client;
    const cfgText = await c.getText('config.json').catch(() => null);
    const cfg = cfgText ? JSON.parse(stripComments(cfgText)) : {};
    if (!cfg.profile) throw new Error('config.json names no profile');
    const dir = `profiles/${cfg.profile}`, entries = await c.list(dir);
    if (!entries.some(e => e.name === 'profile.json')) throw new Error(`${dir} has no profile.json`);
    if (!confirm(`Replace the current profile with "${cfg.profile}" from the board? Save it first if you want to keep it.`)) return;
    const sounds = entries.filter(e => !e.dir && /\.wav$/i.test(e.name)), bytes = sounds.reduce((s, e) => s + e.size, 0);
    const files = [new File([await c.get(`${dir}/profile.json`)], 'profile.json')];
    if (cfg.leds || cfg.imu) setBoardConfig(cfg);   // the board's LEDs and mounting, for the simulator
    let got = 0;
    for (const e of sounds) {
      files.push(new File([await c.get(`${dir}/${e.name}`, a => bdProgress(`Reading ${e.name}: ${Math.round((got + a) / bytes * 100)} %`))], e.name, { type: 'audio/wav' }));
      got += e.size;
    }
    Snd.ensure();
    await importFiles(files);
  });
}

// ---------- files ----------
async function bdList() {
  if (!BD.board) return;
  let entries;
  try { entries = await BD.board.client.list(BD.cwd); } catch (e) { $('#bdFiles').replaceChildren(h('tr', {}, h('td', { class: 'hint' }, e.message))); return; }
  entries.sort((a, b) => (b.dir - a.dir) || a.name.localeCompare(b.name));
  const join = n => (BD.cwd ? `${BD.cwd}/${n}` : n);
  const crumbs = [h('button', { class: 'minibtn', onclick: () => { BD.cwd = ''; bdList(); } }, 'drive')];
  BD.cwd.split('/').filter(Boolean).forEach((p, i, all) => crumbs.push(' / ', h('button', { class: 'minibtn', onclick: () => { BD.cwd = all.slice(0, i + 1).join('/'); bdList(); } }, p)));
  $('#bdPath').replaceChildren(...crumbs);
  const rows = entries.map(e => h('tr', {},
    h('td', {}, e.dir ? h('a', { href: '#', onclick: ev => { ev.preventDefault(); BD.cwd = join(e.name); bdList(); } }, `${e.name}/`) : e.name),
    h('td', {}, e.dir ? '' : kb(e.size)),
    h('td', { style: 'text-align:right' },
      !e.dir && /\.wav$/i.test(e.name) ? h('button', { class: 'minibtn bdAct', title: 'Play it on the board', onclick: () => bdPlay(join(e.name)) }, '▶') : null,
      e.dir ? null : h('button', { class: 'minibtn bdAct', title: 'Open it in this page: a profile, config.json or a sound', onclick: () => bdOpenFile(join(e.name)) }, 'Open'),
      e.dir ? null : h('button', { class: 'minibtn bdAct', onclick: () => bdDownload(join(e.name), e.size) }, 'Download'),
      h('button', { class: 'minibtn bdAct', onclick: () => bdDelete(join(e.name), e.dir) }, 'Delete'))));
  $('#bdFiles').replaceChildren(...(rows.length ? rows : [h('tr', {}, h('td', { class: 'hint' }, 'Empty'))]));
}
async function bdFetch(path, size) {
  return BD.board.client.get(path, a => bdProgress(`Reading ${path}: ${size ? Math.round(a / size * 100) : 0} %`));
}
async function bdDownload(path, size) {
  await bdBusy('Download', async () => { download(path.split('/').pop(), new Blob([await bdFetch(path, size)])); });
}
async function bdOpenFile(path) {
  await bdBusy('Open', async () => {
    const name = path.split('/').pop(), data = await bdFetch(path);
    Snd.ensure(); await importFiles([new File([data], name, { type: /\.wav$/i.test(name) ? 'audio/wav' : '' })]);
  });
}
async function bdDelete(path, dir) {
  if (!confirm(`Delete ${path}${dir ? ' (only if it is empty)' : ''} from the board?`)) return;
  await bdBusy('Delete', async () => { await BD.board.client.remove(path); bdLog(`deleted ${path}`); });
  bdList();
}
async function bdUpload(fileList) {
  const files = [...fileList], total = files.reduce((s, f) => s + f.size, 0), secs = Math.round(total / UP_BPS);
  if (!files.length || !BD.board) return;
  if (secs > 20 && !confirm(`${kb(total)}: about ${secs} s over Bluetooth. Send anyway?`)) return;
  await bdBusy('Upload', async () => {
    for (const f of files) {
      const path = BD.cwd ? `${BD.cwd}/${f.name}` : f.name;
      await BD.board.client.put(path, new Uint8Array(await f.arrayBuffer()), a => bdProgress(`Sending ${f.name}: ${Math.round(a / Math.max(1, f.size) * 100)} %`));
      bdLog(`sent ${path} (${kb(f.size)})`);
    }
  });
  bdList();
}

// ---------- sound on the board ----------
// The board borrows its drive from the PC to load a file, so this works while the PC has the drive.
async function bdPlay(path) {
  await bdBusy('Play', async () => {
    const r = await BD.board.client.exec(`snd.play /data/${path}`);
    bdLog((r.text || r.result).replace(/\s+$/, ''), r.result === 'FAIL' ? 'err' : 'muted');
    if (r.result === 'FAIL') throw new Error((r.text || 'failed').split('\n')[0]);
  });
}
const bdSavedVolume = () => Math.min(1, Math.max(0, +(BD.config?.sound?.volume ?? 1)));
function bdShowVolume(v) { $('#bdVol').value = Math.round(v * 100); $('#bdVolPct').textContent = `${Math.round(v * 100)}%`; }
// The board's volume while the slider moves: the latest value, one request at a time.
const BV = { want: null, sending: false };
async function bdLiveVolume(v) {
  BV.want = v;
  if (BV.sending || !BD.board) return;
  BV.sending = true;
  try {
    while (BV.want != null && BD.board) {
      const x = BV.want; BV.want = null;
      await BD.board.client.exec(`snd.vol ${x.toFixed(2)}`).catch(e => bdLog(`snd.vol: ${e.message}`, 'err'));
    }
  } finally { BV.sending = false; }
}
async function bdSaveVolume() {
  if (!BD.board) return;
  const v = +$('#bdVol').value / 100;
  await bdBusy('Save volume', async () => {
    let text = null;
    try { text = await BD.board.client.getText('config.json'); } catch (e) { /* no config.json yet: a new one */ }
    await BD.board.client.put('config.json', withSoundVolume(text, v));
    bdLog(`config.json: sound.volume ${v}`);
  });
  await bdReadConfig();
}

// ---------- console ----------
async function bdExec(line) {
  line = line.trim(); if (!line || !BD.board) return;
  BD.hist.push(line); BD.histAt = BD.hist.length;
  bdLog(`> ${line}`, 'cmd');
  try {
    const r = await BD.board.client.exec(line);
    const text = (r.text || '').replace(/\s+$/, '');
    if (text) bdLog(text + (r.truncated ? '\n(cut short)' : ''), r.result === 'FAIL' ? 'err' : '');
    if (!text.includes('@result')) bdLog(r.result, r.result === 'FAIL' ? 'err' : 'muted');
  } catch (e) { bdLog(e.message, 'err'); }
}

// Turn the board off (power.off): it answers, runs the profile's shutdown blocks, and goes. On USB it cannot cut its
// power and waits in standby, so the page lets go of it either way.
async function bdPowerOff() {
  const b = BD.board;
  if (!b || !confirm('Turn the board off? It disconnects. Press the trigger to turn it on again.')) return;
  try {
    const r = await b.client.powerOff();
    bdLog(r.usb ? 'turning off: on USB the board stays in standby until it is unplugged or the trigger is pressed' : 'turning off');
    setTimeout(() => { if (BD.board === b) b.disconnect(); }, (r.after_ms || 300) + 500);
  } catch (e) { toast(e.message); }
}

function wireBoard() {
  $('#boardBtn').onclick = bdConnect;
  $('#boardBtn').title = NerfBle.supported() ? 'Connect to a board over Bluetooth' : NerfBle.whyNot();
  $('#sendBtn').onclick = bdSendProfile;
  $('#bdSend').onclick = bdSendProfile;
  $('#bdLoad').onclick = bdOpenBoardProfile;
  $('#bdRefresh').onclick = () => { bdRefresh(); bdReadConfig(); };
  $('#bdReboot').onclick = async () => { if (confirm('Restart the board? It disconnects.')) { try { await BD.board.client.reboot(); } catch (e) { toast(e.message); } } };
  $('#bdOff').onclick = bdPowerOff;
  $('#bdDisc').onclick = () => BD.board && BD.board.disconnect();
  $('#bdUpBtn').onclick = () => $('#bdUpIn').click();
  $('#bdVol').oninput = e => { const v = +e.target.value / 100; $('#bdVolPct').textContent = `${e.target.value}%`; bdLiveVolume(v); };
  $('#bdVolSave').onclick = bdSaveVolume;
  $('#bdStop').onclick = () => BD.board && BD.board.client.exec('snd.stop').catch(e => toast(e.message));
  $('#bdUpIn').onchange = e => { const fl = [...e.target.files]; e.target.value = ''; bdUpload(fl); };
  const inp = $('#bdCmd');
  inp.addEventListener('keydown', e => {
    if (e.key === 'Enter') { bdExec(inp.value); inp.value = ''; }
    else if (e.key === 'ArrowUp' && BD.histAt > 0) { inp.value = BD.hist[--BD.histAt]; e.preventDefault(); }
    else if (e.key === 'ArrowDown') { BD.histAt = Math.min(BD.hist.length, BD.histAt + 1); inp.value = BD.hist[BD.histAt] || ''; e.preventDefault(); }
  });
  document.querySelectorAll('[data-cmd]').forEach(b => { b.onclick = () => bdExec(b.dataset.cmd); });
  window.addEventListener('beforeunload', () => { if (BD.board) BD.board.disconnect(); });
}
wireBoard();

// ---------- running and watching the profile on the board ----------
// The block editor's Run on board, Fire, Stop all and variable chips (blocks.js). Fire, Stop all and the chips go to the
// board while one is connected, unless the simulator is being watched; else to the simulator.
const runTarget = src => (BD.board && src !== 'sim') ? 'board' : 'sim';
async function bdEngine(label, fn) {
  if (!BD.board) { toast('Connect a board first'); return null; }
  try { return await fn(BD.board.client); } catch (e) { toast(`${label}: ${e.message}`); bdLog(`${label}: ${e.message}`, 'err'); return null; }
}
async function bdRunPage(name) {
  const r = await bdEngine('Run on board', c => c.engineRun(name));
  if (r) toast(`${name} started on ${BD.board.name}`);
}
async function bdFire(i, start) {
  const r = await bdEngine('Fire on board', c => c.engineFire(i));
  if (r) bdLog(`fired start block ${i + 1}${start ? ` (${start.on} → ${start.page})` : ''}`);
}
const bdStopAll = () => bdEngine('Stop all on board', c => c.engineStop('all'));
const bdSetVar = (name, v) => bdEngine('Set on board', c => c.engineSet(name, v));
// Watch: board. The reply holds the first snapshot; "trace" events follow (bdTrace).
async function bdWatch(on) {
  if (!BD.board || BD.tracing === on) return;
  const r = await bdEngine('Watch the board', c => c.traceStream(on));
  if (!r) return;
  BD.tracing = !!r.on;
  if (r.on && ED.blocks) {
    if (r.profile && r.profile.toLowerCase() !== profileFolder().toLowerCase())
      toast(`${BD.board.name} runs the profile "${r.profile}", not this one: the blocks will not match. Send this one first`);
    ED.blocks.watch({ src: 'board', t: r.t, rec: [], snap: r.snap });
  }
}
function bdTrace(ev) { if (ED.blocks) ED.blocks.watch({ src: 'board', ...ev }); }

// Live: each edit goes to the board about a second after the last one, profile.json only. The board reloads it if it
// is the active profile, keeping its variables and pages where they still fit. Sounds and config.json go with Send.
function bdLiveChanged() {
  if (!BD.board || !ED.blocks || !ED.blocks.live) return;
  clearTimeout(BD.liveT); BD.liveT = setTimeout(bdLiveSend, 1000);
}
async function bdLiveSend() {
  if (!BD.board || !ED.blocks || !ED.blocks.live) return;
  if (BD.busy || BD.liveBusy) { clearTimeout(BD.liveT); BD.liveT = setTimeout(bdLiveSend, 500); return; }
  BD.liveBusy = true;
  const folder = profileFolder(), path = `profiles/${folder}/profile.json`, c = BD.board.client;
  try {
    const data = new TextEncoder().encode(JSON.stringify(P, null, 2) + '\n');
    const r = await c.putIfChanged(path, data);
    BD.liveSent = (BD.liveSent || 0) + 1;
    bdLog(r === false ? `live: ${path} unchanged` : `live: sent ${path} (${kb(data.length)})`, 'muted');
    if (BD.config && BD.config.profile !== folder && !BD.liveWarned) {
      BD.liveWarned = true;
      toast(`Live: ${BD.board.name} runs "${BD.config.profile || 'no profile'}", not "${folder}". Send this profile once (it makes it the active one), then edits show at once`);
    }
  } catch (e) { bdLog(`live: ${e.message}`, 'err'); toast(`Live: ${e.message}`); }
  finally { BD.liveBusy = false; }
}
function bdLive(on) {
  BD.liveWarned = false;
  if (on) { bdLog('live: on'); bdLiveChanged(); clearTimeout(BD.liveT); BD.liveT = setTimeout(bdLiveSend, 50); }
  else { clearTimeout(BD.liveT); bdLog('live: off'); }
}
// The simulator's TRIGGER and SIDE buttons press the board's too (engine.button: the board's own button timing).
function bdButtonsUi() { const l = $('#btnBoardWrap'); if (l) l.hidden = !BD.board; }
function bdButton(n, down) {
  if (!BD.board || !$('#btnBoard') || !$('#btnBoard').checked) return;
  BD.board.client.engineButton(n, down).catch(e => bdLog(`button: ${e.message}`, 'err'));
}
