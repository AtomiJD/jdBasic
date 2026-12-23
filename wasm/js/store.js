// The visitor's files: /home/user in the runtime's file system, kept in the
// browser's database, plus the draft of the program being edited. Whether
// the page runs a program from a link is decided here, at load, before
// anything of the visitor is read.
const store = (function(){
  const HOME = '/home/user', GUEST = '/guest';
  const query = new URLSearchParams(location.search);
  const quiet = !!query.get('fs');   // a chromeless game page shows no messages
  const sleep = ms => new Promise(r => setTimeout(r, ms));

  // ---- what the address asks for ----
  // {kind:'data', data}: the program stands in the address itself.
  // {kind:'url', url}: it lies on another address. null: a page of our own.
  // An address counts as foreign by where the browser would fetch it from,
  // so //host/x, \\host\x and data: are foreign like https://host/x.
  function readLink(){
    if (location.hash.startsWith('#p=')) return { kind:'data', data:location.hash.slice(3) };
    const prog = query.get('prog');
    if (!prog) return null;
    if (/^\s*https?:\/\//i.test(prog)) return { kind:'url', url:prog.trim() };
    // Only a page of this site can make a blob: address of this site.
    if (/^blob:/i.test(prog)){
      try { if (location.origin !== 'null' && new URL(prog).origin === location.origin) return null; } catch(e){}
      return { kind:'url', url:prog };
    }
    for (const p of [prog, prog + '.jdb']){
      let u;
      try { u = new URL(p, location.href); } catch(e){ return { kind:'url', url:prog }; }
      if (u.origin !== location.origin || u.protocol !== location.protocol) return { kind:'url', url:u.href };
    }
    return null;
  }
  const link = readLink();
  const guest = !!link;
  const root = guest ? GUEST : HOME;
  // A link pasted into an open page changes only the part behind #, which
  // loads nothing by itself.
  const firstHash = location.hash;
  window.addEventListener('hashchange', ()=>{
    if (location.hash.startsWith('#p=') && location.hash !== firstHash) location.reload();
  });

  // ---- building blocks of the page ----
  // An element; attrs also takes text, onclick and the like, and booleans.
  function el(tag, attrs, ...kids){
    const e = document.createElement(tag);
    for (const [k, v] of Object.entries(attrs || {})){
      if (k === 'text') e.textContent = v;
      else if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
      else if (typeof v === 'boolean') e[k] = v;
      else e.setAttribute(k, v);
    }
    e.append(...kids); return e;
  }
  const sizeText = n => n < 1000 ? n + ' bytes' : n < 1e6 ? (n / 1000).toFixed(1) + ' KB' : (n / 1e6).toFixed(1) + ' MB';
  // A modal dialog of the browser: the page behind it takes no input, and Esc
  // closes it. Keys stay inside, away from a running graphics program.
  function modal(cls, label){
    const d = el('dialog', { class:'jd-dialog ' + cls, 'aria-label':label });
    for (const t of ['keydown', 'keyup', 'keypress']) d.addEventListener(t, e => e.stopPropagation());
    return d;
  }

  // ---- messages ----
  let noteBox = null;
  // Shows one line above the page. action: {label, run} adds a button.
  function note(text, action){
    if (quiet) return;
    if (!noteBox){
      noteBox = document.createElement('div');
      noteBox.id = 'store-note'; noteBox.setAttribute('role', 'status');
      document.body.appendChild(noteBox);
    }
    noteBox.textContent = '';
    const line = document.createElement('span'); line.textContent = text;
    noteBox.appendChild(line);
    const button = (label, run)=>{
      const b = document.createElement('button'); b.type = 'button'; b.textContent = label;
      b.addEventListener('click', ()=>{ noteBox.hidden = true; if (run) run(); });
      noteBox.appendChild(b);
    };
    if (action) button(action.label, action.run);
    button('Close');
    noteBox.hidden = false;
  }

  // ---- names ----
  // Bidirectional and zero-width characters can make a name look like another.
  const ODD = /[\u0000-\u001f\u007f-\u009f\u200b-\u200f\u2028-\u202e\u2060-\u2069\ufeff]/;
  // '' when the name can stand for a file or folder, else what is wrong.
  function nameError(name){
    if (!name || !name.trim()) return 'Type a name.';
    if (name !== name.trim()) return 'A name cannot start or end with a space.';
    if (name === '.' || name === '..') return 'This name is taken by the file system.';
    if (/[\\\/:*?"<>|]/.test(name) || ODD.test(name)) return 'A name cannot contain \\ / : * ? " < > |';
    if (name.length > 100) return 'A name has at most 100 characters.';
    return '';
  }
  // The same for a path of a shared file, given relative to its project.
  function pathError(path){
    if (typeof path !== 'string' || !path) return 'empty name';
    const parts = path.split('/');
    if (parts.length > 8) return 'too many folders';
    for (const p of parts){ const bad = nameError(p); if (bad) return bad; }
    return '';
  }

  // ---- the runtime's file system ----
  const fs = ()=> ide.fs;
  const parent = p => p.slice(0, p.lastIndexOf('/')) || '/';
  const base = p => p.slice(p.lastIndexOf('/') + 1);
  function stat(p){
    try {
      const s = fs().lstat(p);
      const dir = fs().isDir(s.mode);
      if (!dir && !fs().isFile(s.mode)) return null;
      const mtime = +new Date(s.mtime);
      return { path:p, dir, size: dir ? 0 : s.size, mtime, sig: dir ? 'dir' : mtime + ':' + s.size };
    } catch(e){ return null; }
  }
  const exists = p => !!stat(p);
  function mkdirs(p){
    let at = '';
    for (const part of p.split('/')){
      if (!part) continue;
      at += '/' + part;
      if (!exists(at)) fs().mkdir(at);
    }
  }
  // Every file and folder below a folder, folders before what they hold.
  function walk(dir, out = []){
    let names = [];
    try { names = fs().readdir(dir); } catch(e){ return out; }
    for (const n of names){
      if (n === '.' || n === '..') continue;
      const s = stat((dir === '/' ? '' : dir) + '/' + n);
      if (!s) continue;
      out.push(s);
      if (s.dir) walk(s.path, out);
    }
    return out;
  }
  const read = p => fs().readFile(p);
  function readText(p){ try { return new TextDecoder().decode(read(p)); } catch(e){ return null; } }
  function write(p, data){ mkdirs(parent(p)); fs().writeFile(p, data); touched(); }
  function mkdir(p){ mkdirs(p); touched(); }
  function removeTree(p){
    const s = stat(p); if (!s) return;
    if (s.dir){
      for (const c of walk(p).reverse()) c.dir ? fs().rmdir(c.path) : fs().unlink(c.path);
      fs().rmdir(p);
    } else fs().unlink(p);
  }
  function remove(p){
    removeTree(p);
    if (now.path === p || now.path.startsWith(p + '/')){ now.path = ''; now.edited = true; keepDraft(); }
    touched();
  }
  function move(from, to){
    fs().rename(from, to);
    // A moved file counts as written now, so it wins over an older file that
    // another tab left under the new name.
    const t = Date.now(), s = stat(to);
    for (const f of s.dir ? walk(to) : [s]) if (!f.dir) try { fs().utime(f.path, t, t); } catch(e){}
    if (now.path === from || now.path.startsWith(from + '/')){
      const path = to + now.path.slice(from.length);
      if (now.edited) reopen(source(), path, true); else reopen(readText(path), path, false);
    }
    touched();
  }
  // A name in the folder that is still free: main.jdb, main-2.jdb, ...
  function freeName(dir, name){
    const dot = name.lastIndexOf('.'), stem = dot > 0 ? name.slice(0, dot) : name, ext = dot > 0 ? name.slice(dot) : '';
    let n = name;
    for (let i = 2; exists(dir + '/' + n); i++) n = stem + '-' + i + ext;
    return n;
  }
  function touched(){ return sync(); }

  // ---- the browser's database ----
  // Two tables: 'meta' {path, dir, mtime, size, rev} and 'data' (the bytes, by
  // path). rev is new with every write, so a tab sees that another one wrote.
  let db = null, dbError = null, opening = null;
  const known = new Map();    // path -> {rev, sig}: what this tab and the database agree on
  const seen = new Map();     // path -> sig: what the last look at the file system found
  const refused = new Map();  // path -> {sig, at}: files the database did not take
  const newRev = ()=> Date.now().toString(36) + '-' + Math.random().toString(36).slice(2);
  const wait = req => new Promise((ok, no)=>{ req.onsuccess = ()=> ok(req.result); req.onerror = ()=> no(req.error); });
  const done = tx => new Promise((ok, no)=>{
    tx.oncomplete = ()=> ok(); tx.onabort = tx.onerror = ()=> no(tx.error || new Error('refused')); });

  function openDb(){
    if (db) return Promise.resolve(db);
    if (opening) return opening;
    return opening = new Promise((ok, no)=>{
      const req = indexedDB.open('jdbasic-files', 1);
      req.onupgradeneeded = ()=>{
        req.result.createObjectStore('meta', { keyPath:'path' });
        req.result.createObjectStore('data');
      };
      req.onsuccess = ()=>{
        db = req.result; dbError = null;
        db.onversionchange = ()=>{ db.close(); db = null; };
        // The browser closed it, for example because the site data was
        // cleared: what is still in this tab gets written again.
        db.onclose = ()=>{ db = null; known.clear(); };
        ok(db);
      };
      req.onerror = ()=> no(req.error || new Error('refused'));
      req.onblocked = ()=> no(new Error('blocked'));
    }).finally(()=>{ opening = null; });
  }

  const isFull = e => !!e && (e.name === 'QuotaExceededError' || /quota/i.test(e.message || ''));
  function sayRefused(path, e){
    note(isFull(e)
      ? 'The browser\'s storage for this page is full: "' + path.slice(HOME.length + 1) + '" is not kept. Download it, or delete files you no longer need.'
      : 'The browser did not keep "' + path.slice(HOME.length + 1) + '" (' + ((e && e.message) || 'refused') + '). Download it before you close the page.');
  }

  // Takes over what other tabs wrote, or everything at the first call.
  async function pull(){
    const d = await openDb();
    const tx = d.transaction(['meta', 'data'], 'readonly');
    const metas = await wait(tx.objectStore('meta').getAll());
    const fetched = [];
    const there = new Set();
    for (const m of metas){
      there.add(m.path);
      const k = known.get(m.path);
      if (k && k.rev === m.rev) continue;
      const s = stat(m.path);
      const changedHere = s && !s.dir && (!k || k.sig !== s.sig);
      if (changedHere && s.mtime >= m.mtime) continue;   // the newer write is ours
      fetched.push(m.dir ? { m, bytes:null } : wait(tx.objectStore('data').get(m.path)).then(bytes => ({ m, bytes })));
    }
    for (const { m, bytes } of await Promise.all(fetched)){
      try {
        if (m.dir) mkdirs(m.path);
        else if (bytes){
          mkdirs(parent(m.path));
          fs().writeFile(m.path, bytes);
          fs().utime(m.path, m.mtime, m.mtime);
        } else continue;
        known.set(m.path, { rev:m.rev, sig:stat(m.path).sig });
      } catch(e){ console.warn('files:', m.path, e); }
    }
    // Known here and no longer there: another tab removed it. A file this tab
    // changed since then stays and is written again.
    for (const path of [...known.keys()].sort().reverse()){
      if (there.has(path)) continue;
      const s = stat(path), k = known.get(path);
      known.delete(path);
      if (s && s.sig === k.sig) try { s.dir ? fs().rmdir(path) : fs().unlink(path); } catch(e){}
    }
  }

  // Writes one changed file or folder. Answers 'ok', 'older' when another tab
  // wrote it later, or 'failed'.
  async function pushOne(s){
    try {
      const bytes = s.dir ? null : read(s.path);
      const rev = newRev();
      let older = false;
      const tx = db.transaction(['meta', 'data'], 'readwrite');
      const end = done(tx);
      const meta = tx.objectStore('meta'), data = tx.objectStore('data');
      const get = meta.get(s.path);
      get.onsuccess = ()=>{
        const cur = get.result, k = known.get(s.path);
        if (cur && (!k || cur.rev !== k.rev) && cur.mtime > s.mtime && !s.dir){ older = true; return; }
        meta.put({ path:s.path, dir:s.dir, mtime:s.mtime, size:s.size, rev });
        if (s.dir) data.delete(s.path); else data.put(bytes, s.path);
      };
      await end;
      if (older) return 'older';
      known.set(s.path, { rev, sig:s.sig }); refused.delete(s.path);
      return 'ok';
    } catch(e){
      if (e && e.name === 'InvalidStateError') db = null;
      if (!refused.has(s.path) || refused.get(s.path).sig !== s.sig) sayRefused(s.path, e);
      refused.set(s.path, { sig:s.sig, at:Date.now() });
      return 'failed';
    }
  }
  // Removes what this tab removed, unless another tab wrote it since.
  async function dropOne(path){
    let other = false;
    const tx = db.transaction(['meta', 'data'], 'readwrite');
    const end = done(tx);
    const get = tx.objectStore('meta').get(path);
    get.onsuccess = ()=>{
      const cur = get.result, k = known.get(path);
      if (!cur) return;
      if (!k || cur.rev !== k.rev){ other = true; return; }
      tx.objectStore('meta').delete(path); tx.objectStore('data').delete(path);
    };
    await end;
    known.delete(path);
    return other;
  }

  const channel = !guest && window.BroadcastChannel ? new BroadcastChannel('jdbasic-files') : null;
  let loaded = false, pullWanted = false, asked = false;

  async function push(){
    if (!db) await openDb();
    const onDisk = walk(HOME);
    const paths = new Set(onDisk.map(s => s.path));
    const changed = onDisk.filter(s =>{
      const k = known.get(s.path), r = refused.get(s.path);
      if (k && k.sig === s.sig) return false;
      return !(r && r.sig === s.sig && Date.now() - r.at < 30000);
    });
    const gone = [...known.keys()].filter(p => !paths.has(p));
    const results = await Promise.all(changed.map(pushOne));
    if (results.includes('older')) pullWanted = true;
    let sent = results.includes('ok');
    // A renamed file is a new one and a missing one of the same size: the old
    // copy stays until the new one is safe.
    for (const p of [...refused.keys()]) if (!paths.has(p)) refused.delete(p);
    const sizeOf = sig => sig.split(':')[1];
    const unsafe = new Set([...refused.values()].map(r => sizeOf(r.sig)));
    const drop = gone.filter(p => known.get(p).sig === 'dir' || !unsafe.has(sizeOf(known.get(p).sig)));
    if (drop.length){
      for (const other of await Promise.all(drop.map(dropOne))) if (other) pullWanted = true;
      for (const r of refused.values()) r.at = 0;   // there may be room now
      sent = true;
    }
    if (sent){
      if (channel) channel.postMessage('changed');
      if (!asked && navigator.storage && navigator.storage.persist){ asked = true; navigator.storage.persist().catch(()=>{}); }
    }
  }
  // Tells the page which files differ from the last look.
  function announce(){
    const at = new Map(walk(root).map(s => [s.path, s.sig]));
    const diff = [];
    for (const [p, sig] of at) if (seen.get(p) !== sig) diff.push(p);
    for (const p of seen.keys()) if (!at.has(p)) diff.push(p);
    seen.clear(); for (const [p, sig] of at) seen.set(p, sig);
    for (const path of diff) ide.emit('files', { path });
  }
  async function syncOnce(){
    if (!fs()) return;
    announce();
    if (guest || !loaded) return;
    try {
      await push();
      // Files are not exchanged under a running program.
      if (pullWanted && !ide.running){ pullWanted = false; await pull(); announce(); }
    } catch(e){
      if (!dbError) noStorage(e);
      dbError = e;
      if (e && e.name === 'InvalidStateError') db = null;
    }
  }
  let chain = Promise.resolve();
  // Brings files and database together; resolves when that is done.
  function sync(){ return chain = chain.then(syncOnce, syncOnce); }
  function noStorage(e){
    console.warn('files:', e);
    note('This browser window does not let the page keep files, as private windows often do. They are gone when the tab closes: download what you want to keep.');
  }

  // ---- the program being edited ----
  // path is '' for a program without a file; edited: typed text no file holds.
  const now = { path:'', text:ide.program, edited:false, line:1, col:1 };
  const progName = query.get('prog') || '';
  // A program of a ?prog= page has a draft of its own, so that visiting such
  // a page leaves the visitor's own draft alone.
  const DRAFT = progName ? 'jdb_draft_prog' : 'jdb_draft';
  const plain = t => (t || '').replace(/\r\n?/g, '\n');
  // The program as it is kept: with \n at the line ends on every system, where
  // the editor takes \r\n on Windows.
  const source = ()=> plain(ide.program);
  const same = (a, b)=> a === b || plain(a) === plain(b);
  let editor = null, timer = 0, draftFull = false;

  function keepDraft(){
    clearTimeout(timer); timer = 0;
    if (guest || quiet || !loaded) return;
    if (progName && !now.edited) return;
    const text = JSON.stringify({ prog:progName, src:plain(now.text), path:now.path, line:now.line, col:now.col, edited:now.edited });
    // The tab's own copy survives a reload, the shared one a closed tab.
    let ok = false;
    try { sessionStorage.setItem(DRAFT, text); ok = true; } catch(e){}
    try { localStorage.setItem(DRAFT, text); ok = true; } catch(e){}
    if (!ok && !draftFull) note('This program is too large for the automatic draft, or the browser refuses to keep one. Save it as a file.');
    draftFull = !ok;
  }
  function readDraft(){
    for (const place of ['sessionStorage', 'localStorage']){
      try { const d = JSON.parse(window[place].getItem(DRAFT)); if (d && typeof d.src === 'string') return d; } catch(e){}
    }
    return null;
  }
  const later = ()=>{ clearTimeout(timer); timer = setTimeout(keepDraft, 400); };
  const changedName = ()=> ide.emit('document', { path:now.path, edited:now.edited });

  // Sets a program together with the state it had.
  function reopen(src, path, edited, line, col){
    const at = { line:line || now.line, col:col || now.col };
    ide.setProgram(src, path || HOME_DIR);
    now.edited = !!edited; now.line = at.line; now.col = at.col;
    placeCursor(); keepDraft(); changedName();
  }
  // A path that ends in / names only the folder a program runs in.
  const HOME_DIR = root + '/';
  function placeCursor(){
    if (!editor) return;
    const { line, col } = now;
    setTimeout(()=>{ editor.setPosition({ lineNumber:line, column:col }); editor.revealLineInCenterIfOutsideViewport(line); }, 0);
  }
  ide.on('program', ({ src, path })=>{
    if (!same(src, now.text)){ now.line = 1; now.col = 1; }
    now.text = src; now.edited = false;
    now.path = path && !path.endsWith('/') ? path : '';
    keepDraft();
    changedName();
  });
  ide.on('editor-ready', (e)=>{
    editor = e.editor;
    editor.onDidChangeModelContent((ev)=>{
      const text = editor.getValue();
      if (ev.isFlush){
        // The page put a text in. The same text again is the editor opening:
        // the cursor goes back to its place. Another text without a 'program'
        // event has no known file.
        if (same(text, now.text)){ placeCursor(); return; }
        now.text = text; now.path = ''; now.edited = false; now.line = 1; now.col = 1;
        changedName(); return;
      }
      now.text = text;
      if (!now.edited){ now.edited = true; changedName(); }
      later();
    });
    editor.onDidChangeCursorPosition((ev)=>{
      if (ev.reason === e.monaco.editor.CursorChangeReason.ContentFlush || ev.source === 'model' || ev.source === 'api') return;
      now.line = ev.position.lineNumber; now.col = ev.position.column;
      if (now.path || now.edited) later();
    });
    placeCursor();
  });

  // Writes the open program into a file and makes that its file.
  function save(path){
    path = path || now.path;
    const src = source();
    write(path, src);
    if (path !== now.path) reopen(src, path, false);
    else { now.text = src; now.edited = false; keepDraft(); changedName(); }
    return sync();
  }

  function restoreDraft(){
    let open = null;
    try { open = sessionStorage.getItem('jdb_open'); sessionStorage.removeItem('jdb_open'); } catch(e){}
    const d = readDraft();
    if (progName){
      if (d && d.edited && d.prog === progName)
        note('You changed this program on an earlier visit.', { label:'Bring my version back',
          run: ()=> reopen(d.src, '', true, d.line, d.col) });
      return;
    }
    if (open && exists(open)){
      // Unsaved text of the visitor becomes a file before another program
      // takes its place.
      if (d && d.edited && d.src){
        const name = freeName(HOME, 'unsaved.jdb');
        write(HOME + '/' + name, d.src);
        note('The program you had not saved is kept as ' + name + '.');
      }
      reopen(readText(open), open, false, 1, 1);
      return;
    }
    if (d){
      const src = !d.edited && d.path && exists(d.path) ? readText(d.path) : d.src;
      const kept = d.path && exists(d.path) ? d.path : '';
      reopen(src, kept, d.edited || (!!d.path && !kept), d.line, d.col);
    } else ide.setProgram(ide.program, HOME_DIR);
  }

  // The folder the prompt starts in.
  function enterHome(){
    if ('cwd' in ide) ide.cwd = root;
    else if (!progName || guest) ide.repl('CD ' + root);
  }

  // ---- start ----
  let started;
  const ready = new Promise(ok =>{ started = ok; });
  if (!guest) openDb().catch(()=>{});
  ide.beforeStart.push(async ()=>{
    mkdirs(root);
    if (guest){
      // The page's own start is left out: it would run the program at once
      // and hand it what the site keeps under 'jdb_params'.
      enterHome(); started(); return false;
    }
    const first = pull().then(()=>{ loaded = true; });
    first.catch(()=>{});
    try {
      await Promise.race([first, sleep(4000).then(()=>{ throw new Error('no answer from the browser\'s storage'); })]);
    } catch(e){
      dbError = e; noStorage(e);
      // Files that arrive late are still taken in.
      loaded = true;
    }
    try { announce(); enterHome(); restoreDraft(); } catch(e){ console.error(e); }
    started();
  });

  setInterval(sync, 2000);
  ide.on('run-end', sync);
  // A line typed at the prompt may have written a file (SAVE, KILL).
  ide.term.onData(d => { if (d.includes('\r')) setTimeout(sync, 60); });
  if (channel) channel.onmessage = ()=>{ pullWanted = true; sync(); };
  document.addEventListener('visibilitychange', ()=>{
    if (document.hidden){ keepDraftNow(); sync(); } else { pullWanted = !guest; sync(); }
  });
  window.addEventListener('pagehide', ()=>{ keepDraftNow(); sync(); });
  function keepDraftNow(){ if (timer) keepDraft(); }

  // ---- a shared program becomes the visitor's own ----
  // Writes the files straight into the database as a new project, all or
  // none, and opens the page again without the link. files: Map of relative
  // path to bytes.
  async function adopt(title, files, main){
    const d = await openDb();
    let name = (title || '').replace(/[\\\/:*?"<>|]/g, ' ').replace(new RegExp(ODD.source, 'g'), '').replace(/\s+/g, ' ').trim().slice(0, 60).trim();
    if (nameError(name)) name = 'shared program';
    const tx = d.transaction(['meta', 'data'], 'readwrite');
    const end = done(tx);
    const meta = tx.objectStore('meta'), data = tx.objectStore('data');
    let dir = '';
    const keys = meta.getAllKeys();
    keys.onsuccess = ()=>{
      const top = new Set(keys.result.map(k => k.slice(HOME.length + 1).split('/')[0].toLowerCase()));
      let n = name;
      for (let i = 2; top.has(n.toLowerCase()); i++) n = name + ' ' + i;
      dir = HOME + '/' + n;
      const t = Date.now(), folders = new Set([dir]);
      for (const [rel, bytes] of files){
        const path = dir + '/' + rel;
        for (let p = parent(path); p.length > dir.length; p = parent(p)) folders.add(p);
        meta.put({ path, dir:false, mtime:t, size:bytes.length, rev:newRev() });
        data.put(bytes, path);
      }
      for (const path of folders) meta.put({ path, dir:true, mtime:t, size:0, rev:newRev() });
    };
    await end;
    sessionStorage.setItem('jdb_open', dir + '/' + main);
    if (window.BroadcastChannel){ const c = new BroadcastChannel('jdbasic-files'); c.postMessage('changed'); c.close(); }
    leaveGuest();
  }
  function leaveGuest(){
    history.replaceState(null, '', location.pathname);
    location.reload();
  }

  // The folder that holds everything belonging to a file: the first folder
  // under /home/user, or '' for a file that lies in no project.
  function projectOf(path){
    if (guest) return path.startsWith(GUEST + '/') ? GUEST : '';
    if (!path.startsWith(HOME + '/')) return '';
    const rest = path.slice(HOME.length + 1), i = rest.indexOf('/');
    return i < 0 ? '' : HOME + '/' + rest.slice(0, i);
  }

  return {
    el, modal, sizeText, guest, link, root, ready, quiet, note, sync, adopt, leaveGuest,
    nameError, pathError, ODD, projectOf, freeName,
    exists, stat, walk, read, readText, write, mkdir, remove, move, save, reopen,
    parent, base,
    get path(){ return now.path; },
    get edited(){ return now.edited; },
    get source(){ return source(); }
  };
})();
