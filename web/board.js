// The connected board, for index.html: connect over Bluetooth (ble.js), show its status, send the profile, browse its
// drive and run test commands. Uses the page's helpers ($, h, toast, download, logSys) and its profile and sounds (P,
// Snd, soundRefs, setProfile, setBoardConfig, importFiles, stripComments) and format.js (withActiveProfile, withSoundVolume). The simulator works the same with or
// without a board.
'use strict';
const BD = { board: null, status: null, config: null, cwd: '', busy: false, timer: 0, hist: [], histAt: 0 };
const kb = n => n < 1024 ? `${n} B` : n < 1048576 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1048576).toFixed(2)} MB`;
const UP_BPS = 11000;   // measured upload speed over Bluetooth, for the time estimates (components/link/README.md)
const profileFolder = () => (P.name || 'profile').replace(/[^\w\- ]+/g, '').trim().replace(/\s+/g, '_') || 'profile';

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
      onEvent: ev => ev.ev === 'imu' ? onBoardImu(ev) : logSys(`board: ${JSON.stringify(ev)}`),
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
  BD.timer = setInterval(() => { if (!BD.busy && $('#boardPanel').open && !document.hidden) bdRefresh(); }, 5000);
  // Motion from the board's own sensor, unless a phone or a recording is in use.
  if (M.src === 'synth') { setSource('board'); toast(`Motion now comes from ${BD.board.name}'s sensor. Motion source: Simulated to go back`); }
}
function bdGone() {
  const name = BD.board ? BD.board.name : 'the board';
  BD.board = null; clearInterval(BD.timer);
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
async function bdSendProfile() {
  if (!BD.board) return;
  const folder = profileFolder(), dir = `profiles/${folder}`, enc = new TextEncoder();
  const files = [{ path: `${dir}/profile.json`, data: enc.encode(JSON.stringify(P, null, 2) + '\n') }];
  let missing = 0;
  for (const name of soundRefs().keys()) {
    const f = Snd.files.get(name.toLowerCase());
    if (f) files.push({ path: `${dir}/${f.name}`, data: f.data }); else missing++;
  }
  const total = files.reduce((s, f) => s + f.data.length, 0), secs = Math.round(total / UP_BPS);
  if (secs > 20 && !confirm(`${files.length} files, ${kb(total)}: about ${secs} s over Bluetooth. Copying through the USB drive is faster.\n\nSend over Bluetooth anyway?`)) return;
  const makeActive = $('#bdActive').checked;
  await bdBusy('Send', async () => {
    const t0 = performance.now(); let done = 0;
    for (const f of files) {
      await BD.board.client.put(f.path, f.data, a => bdProgress(`Sending ${f.path.split('/').pop()}: ${Math.round((done + a) / Math.max(1, total) * 100)} %`));
      done += f.data.length;
      bdLog(`sent ${f.path} (${kb(f.data.length)})`);
    }
    let note = '';
    if (makeActive && (!BD.config || BD.config.profile !== folder)) {
      let text = null;
      try { text = await BD.board.client.getText('config.json'); } catch (e) { /* no config.json yet: a new one */ }
      await BD.board.client.put('config.json', withActiveProfile(text, folder));
      note = `, and made it the active profile`;
    }
    const s = (performance.now() - t0) / 1000;
    toast(`Sent "${P.name}" to ${dir} in ${s.toFixed(1)} s${note}${missing ? `. ${missing} sound${missing > 1 ? 's have' : ' has'} no file and ${missing > 1 ? 'were' : 'was'} not sent` : ''}`);
    bdLog(`sent ${files.length} files, ${kb(total)} in ${s.toFixed(1)} s (${kb(Math.round(total / s))}/s)${note}`);
    await bdReadConfig();
  });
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

function wireBoard() {
  $('#boardBtn').onclick = bdConnect;
  $('#boardBtn').title = NerfBle.supported() ? 'Connect to a board over Bluetooth' : NerfBle.whyNot();
  $('#sendBtn').onclick = bdSendProfile;
  $('#bdSend').onclick = bdSendProfile;
  $('#bdLoad').onclick = bdOpenBoardProfile;
  $('#bdRefresh').onclick = () => { bdRefresh(); bdReadConfig(); };
  $('#bdReboot').onclick = async () => { if (confirm('Restart the board? It disconnects.')) { try { await BD.board.client.reboot(); } catch (e) { toast(e.message); } } };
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
