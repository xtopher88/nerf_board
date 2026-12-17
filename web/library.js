// The shared sound library, for index.html and phone.html: a list of sounds and profile packs (index.json, made by the
// blaster-fx-sounds repository's tools/build_index.py), searched by tag, tried in the browser, and added to the profile.
//
//   BfxLib.load(url)           -> reads index.json from a URL (the default: the repository on GitHub)
//   BfxLib.loadFolder(files)   -> or from a folder picked on this computer (a checkout of the repository), for testing
//   BfxLib.file(path)          -> Uint8Array of a file the index names; kept in IndexedDB, so a second use needs no network
//   BfxLib.search(q, tag)      -> the sounds that match
//   BfxLib.panel(host)         -> the Library panel. host: { names() (the profile's sound names), add(sound, u8, name),
//                                 install(pack, profileText, [{ name, data }]), note (a line under the title) }
//
// Everything in index.json comes from other people: it is shown as text only, links only when they are http(s), and a
// file path must stay inside the library's folder.
(function (root) {
  'use strict';
  const S = root.BfxSound;
  const DEFAULT_URL = 'https://raw.githubusercontent.com/xtopher88/blaster-fx-sounds/main/index.json';
  const URL_KEY = 'bfx.libraryUrl';
  const L = { url: null, index: null, base: null, folder: null, error: '', loading: false, q: '', tag: '' };
  const kb = n => n < 1024 ? `${n} B` : n < 1048576 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1048576).toFixed(2)} MB`;
  function getUrl() { try { return root.localStorage.getItem(URL_KEY) || DEFAULT_URL; } catch (e) { return DEFAULT_URL; } }
  function setUrl(u) { try { if (u && u !== DEFAULT_URL) root.localStorage.setItem(URL_KEY, u); else root.localStorage.removeItem(URL_KEY); } catch (e) { /* not kept */ } }

  // ---------- reading ----------
  const safePath = p => typeof p === 'string' && p.length < 300 && !p.startsWith('/') && !p.includes('\\') && !p.split('/').some(x => x === '..' || x === '');
  function check(ix) {
    if (!ix || typeof ix !== 'object' || !Array.isArray(ix.sounds)) throw new Error('not a sound library index (no "sounds" list)');
    if (!/^blaster-fx-sounds\/1$/.test(ix.format || '')) throw new Error(`unknown library format "${ix.format}"`);
    const str = (v, n = 200) => (typeof v === 'string' ? v.slice(0, n) : '');
    ix.sounds = ix.sounds.filter(s => s && safePath(s.file) && /\.wav$/i.test(s.file)).map(s => ({
      id: str(s.id, 80), name: str(s.name, 80) || str(s.id, 80), tags: Array.isArray(s.tags) ? s.tags.map(t => str(t, 30).toLowerCase()).filter(Boolean) : [],
      ms: +s.ms || 0, rate: +s.rate || 0, encoding: str(s.encoding, 20), bytes: +s.bytes || 0, author: str(s.author), licence: str(s.licence, 40),
      source_url: /^https?:\/\//.test(s.source_url || '') ? str(s.source_url, 300) : '', file: s.file, crc32: str(s.crc32, 8) }));
    ix.packs = (Array.isArray(ix.packs) ? ix.packs : []).filter(p => p && safePath(p.profile) && p.sounds && typeof p.sounds === 'object').map(p => ({
      id: str(p.id, 80), name: str(p.name, 80), description: str(p.description, 400), author: str(p.author), licence: str(p.licence, 40),
      profile: p.profile, sounds: Object.fromEntries(Object.entries(p.sounds).filter(([k, v]) => typeof v === 'string' && /^[^\\/:*?"<>|]+\.wav$/i.test(k)).map(([k, v]) => [k, v.slice(0, 80)])) }));
    return ix;
  }
  async function load(url) {
    L.loading = true; L.error = '';
    try {
      const r = await fetch(url, { cache: 'no-cache' });
      if (!r.ok) throw new Error(`${r.status} ${r.statusText}`.trim());
      L.index = check(await r.json()); L.url = url; L.base = new URL('.', new URL(url, root.location ? root.location.href : undefined)).href; L.folder = null;
      setUrl(url);
    } catch (e) { L.error = `${url}: ${e.message}`; throw e; } finally { L.loading = false; }
    return L.index;
  }
  // A folder picked with <input webkitdirectory>: the files are keyed by their path below the folder.
  async function loadFolder(files) {
    L.error = '';
    const map = new Map();
    for (const f of files) map.set((f.webkitRelativePath || f.name).split('/').slice(1).join('/') || f.name, f);
    const ixf = map.get('index.json');
    if (!ixf) { L.error = 'that folder has no index.json'; throw new Error(L.error); }
    try { L.index = check(JSON.parse(await ixf.text())); } catch (e) { L.error = `index.json: ${e.message}`; throw e; }
    L.folder = map; L.url = null; L.base = null;
    return L.index;
  }

  // Files, kept in IndexedDB by library and path (and CRC-32 when the index gives one, so a changed file is read again).
  const DB = {
    db: null,
    open() {
      if (this.db) return this.db;
      this.db = new Promise((res, rej) => { const r = indexedDB.open('bfx-library', 1); r.onupgradeneeded = () => r.result.createObjectStore('files'); r.onsuccess = () => res(r.result); r.onerror = () => rej(r.error); });
      return this.db;
    },
    async get(k) { try { const db = await this.open(); return await new Promise(res => { const q = db.transaction('files').objectStore('files').get(k); q.onsuccess = () => res(q.result || null); q.onerror = () => res(null); }); } catch (e) { return null; } },
    async put(k, v) { try { const db = await this.open(); db.transaction('files', 'readwrite').objectStore('files').put(v, k); } catch (e) { /* not kept */ } },
  };
  async function file(path, crc = '') {
    if (!safePath(path)) throw new Error(`bad path in the library: ${path}`);
    if (L.folder) { const f = L.folder.get(path); if (!f) throw new Error(`${path} is not in the folder`); return new Uint8Array(await f.arrayBuffer()); }
    const u = new URL(path, L.base).href;
    if (!u.startsWith(L.base)) throw new Error(`bad path in the library: ${path}`);
    const key = `${u}#${crc}`, kept = root.indexedDB ? await DB.get(key) : null;
    if (kept) return kept;
    const r = await fetch(u);
    if (!r.ok) throw new Error(`${path}: ${r.status} ${r.statusText}`.trim());
    const data = new Uint8Array(await r.arrayBuffer());
    if (root.indexedDB) DB.put(key, data);
    return data;
  }
  const soundById = id => L.index && L.index.sounds.find(s => s.id === id);
  function search(q = L.q, tag = L.tag) {
    if (!L.index) return [];
    const words = String(q || '').toLowerCase().split(/\s+/).filter(Boolean);
    return L.index.sounds.filter(s => (!tag || s.tags.includes(tag)) && words.every(w => s.name.toLowerCase().includes(w) || s.id.toLowerCase().includes(w) || s.tags.some(t => t.includes(w))));
  }

  // ---------- trying a sound here ----------
  function preview(u8) {
    const AC = root.AudioContext || root.webkitAudioContext, w = S.decodeWav(u8); if (!AC || !w) return;
    preview.ctx ||= new AC();
    const b = preview.ctx.createBuffer(1, Math.max(1, w.frames), w.rate); b.getChannelData(0).set(w.pcm);
    try { preview.src && preview.src.stop(); } catch (e) { /* ended */ }
    const src = preview.ctx.createBufferSource(); src.buffer = b; src.connect(preview.ctx.destination); src.start(); preview.src = src;
  }

  // ---------- the panel ----------
  function el(tag, props, ...kids) {
    const e = document.createElement(tag);
    for (const [k, v] of Object.entries(props || {})) {
      if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
      else if (k === 'class') e.className = v;
      else if (k === 'style') e.style.cssText = v;
      else if (k in e && typeof v !== 'string') e[k] = v;
      else e.setAttribute(k, v);
    }
    for (const c of kids.flat()) if (c != null && c !== false) e.append(c.nodeType ? c : String(c));
    return e;
  }
  function style() {
    if (document.getElementById('bfxLibCss')) return;
    document.head.append(el('style', { id: 'bfxLibCss' }, `
.bfxlib .r{display:flex;gap:6px;align-items:center;flex-wrap:wrap;margin:4px 0}
.bfxlib .r input[type=text]{flex:1;min-width:120px;width:auto}
.bfxlib .tags button{font-size:12px;padding:1px 8px;min-height:0;border-radius:12px}
.bfxlib .tags button.on{border-color:var(--accent);color:var(--accent)}
.bfxlib .snd{border-top:1px solid var(--line);padding:5px 0;display:flex;gap:6px;align-items:center;flex-wrap:wrap}
.bfxlib .snd .n{flex:1;min-width:140px}
.bfxlib .m{color:var(--muted);font-size:12px}
.bfxlib select{width:auto;min-height:0}
.bfxlib .err{color:var(--err)}`));
  }
  function panel(host) {
    style();
    const box = el('div', { class: 'bfxlib' });
    const render = () => {
      const urlIn = el('input', { type: 'text', value: L.url || getUrl(), spellcheck: 'false', autocomplete: 'off', title: 'Where the library\'s index.json is' });
      const pick = el('input', { type: 'file', webkitdirectory: true, multiple: true, hidden: true, onchange: async e => {
        const fl = [...e.target.files]; e.target.value = '';
        try { await loadFolder(fl); } catch (err) { /* shown */ }
        render();
      } });
      const kids = [
        host.note ? el('div', { class: 'm' }, host.note) : null,
        el('div', { class: 'r' }, urlIn,
          el('button', { type: 'button', class: 'small', disabled: L.loading, onclick: async () => { try { await load(urlIn.value.trim() || DEFAULT_URL); } catch (e) { /* shown */ } render(); } }, L.loading ? 'Loading…' : 'Load'),
          el('button', { type: 'button', class: 'small', title: 'A copy of the library on this computer: the folder with index.json in it', onclick: () => pick.click() }, 'Folder…'), pick),
        L.error ? el('div', { class: 'err' }, L.error) : null];
      if (L.index) {
        const ix = L.index, tags = new Map();
        for (const s of ix.sounds) for (const t of s.tags) tags.set(t, (tags.get(t) || 0) + 1);
        const qIn = el('input', { type: 'text', value: L.q, placeholder: 'Search: name or tag', oninput: () => { L.q = qIn.value; list.replaceChildren(...rows()); } });
        const names = host.names ? host.names() : [];
        const rows = () => {
          const hits = search();
          return hits.length ? hits.slice(0, 100).map(s => {
            const as = el('select', { title: 'The name it gets in the profile: one the profile names, or its own' },
              el('option', { value: '' }, `as ${s.id}.wav`), names.map(n => el('option', { value: n }, `as ${n}`)));
            const busy = async (btn, fn) => { btn.disabled = true; try { await fn(); } catch (e) { L.error = e.message; render(); } finally { btn.disabled = false; } };
            const play = el('button', { type: 'button', class: 'small', title: 'Try it in this browser' }, '▶');
            play.onclick = () => busy(play, async () => preview(await file(s.file, s.crc32)));
            const add = el('button', { type: 'button', class: 'small' }, 'Add');
            add.onclick = () => busy(add, async () => { await host.add(s, await file(s.file, s.crc32), as.value || `${s.id}.wav`); });
            return el('div', { class: 'snd' },
              el('div', { class: 'n' }, el('b', {}, s.name), el('div', { class: 'm' },
                `${(s.ms / 1000).toFixed(2)} s, ${kb(s.bytes)}, ${s.encoding === 'ima-adpcm' ? 'ADPCM' : 'PCM'} · ${s.tags.join(', ')} · ${s.licence}${s.author ? `, ${s.author}` : ''} `,
                s.source_url ? el('a', { href: s.source_url, target: '_blank', rel: 'noopener noreferrer' }, 'source') : null)),
              play, as, add);
          }) : [el('div', { class: 'm' }, 'No sound matches.')];
        };
        const list = el('div', {}, rows());
        kids.push(el('div', { class: 'r' }, qIn),
          el('div', { class: 'r tags' }, el('button', { type: 'button', class: L.tag ? '' : 'on', onclick: () => { L.tag = ''; render(); } }, `all ${ix.sounds.length}`),
            [...tags].sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0])).map(([t, n]) => el('button', { type: 'button', class: L.tag === t ? 'on' : '', onclick: () => { L.tag = L.tag === t ? '' : t; render(); } }, `${t} ${n}`))),
          list);
        if (ix.packs.length) {
          kids.push(el('div', { class: 'm', style: 'margin-top:8px' }, 'Packs: a profile and its sounds.'));
          for (const p of ix.packs) {
            const btn = el('button', { type: 'button', class: 'small' }, 'Install');
            btn.onclick = async () => {
              btn.disabled = true;
              try {
                const prof = new TextDecoder().decode(await file(p.profile));
                const files = [];
                for (const [name, id] of Object.entries(p.sounds)) {
                  const s = soundById(id); if (!s) throw new Error(`the pack names a sound the library does not have: ${id}`);
                  files.push({ name, data: await file(s.file, s.crc32) });
                }
                await host.install(p, prof, files);
              } catch (e) { L.error = `${p.name}: ${e.message}`; render(); } finally { btn.disabled = false; }
            };
            kids.push(el('div', { class: 'snd' }, el('div', { class: 'n' }, el('b', {}, p.name), el('div', { class: 'm' },
              `${p.description}${p.description ? ' · ' : ''}${Object.keys(p.sounds).length} sounds · ${p.licence}${p.author ? `, ${p.author}` : ''}`)), btn));
          }
        }
      } else if (!L.error) kids.push(el('div', { class: 'm' }, 'Load the library to search it.'));
      box.replaceChildren(...kids.filter(Boolean));
    };
    render();
    return box;
  }

  root.BfxLib = { DEFAULT_URL, state: L, load, loadFolder, file, search, preview, panel, check, safePath };
  if (typeof module === 'object' && module.exports) module.exports = root.BfxLib;
})(typeof self !== 'undefined' ? self : globalThis);
