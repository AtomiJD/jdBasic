// Programs as links: the Share dialog, and the card a program from a link
// waits on. Everything that comes out of a link is shown as plain text only.
const share = (function(){
  const MAX_LINK = 100000;       // characters of the packed program, both ways
  const MAX_OPEN = 4000000;      // bytes of the unpacked JSON
  const MAX_FILES = 200;
  const MAX_FETCH = 1000000;     // bytes of one file from another address
  const CHAT_LINK = 8000;        // beyond this many chat programs cut a link
  const EXT = /\.(jdb|bas)$/i;

  // ---- small helpers ----
  const { el, modal, sizeText } = store;
  const clean = (t, max)=> (typeof t === 'string' ? t : '').replace(new RegExp(store.ODD.source, 'g'), '').trim().slice(0, max);
  const count = (n, word)=> n + ' ' + word + (n === 1 ? '' : 's');
  const numeral = n => n.toLocaleString('en-US');
  const utf8 = t => new TextEncoder().encode(t);
  const strict = new TextDecoder('utf-8', { fatal:true, ignoreBOM:true });
  const own = (o, k)=> Object.prototype.hasOwnProperty.call(o, k);

  function toBase64(bytes){
    let s = '';
    for (let i = 0; i < bytes.length; i += 8192) s += String.fromCharCode(...bytes.subarray(i, i + 8192));
    return btoa(s);
  }
  function fromBase64(text){
    const s = atob(text), out = new Uint8Array(s.length);
    for (let i = 0; i < s.length; i++) out[i] = s.charCodeAt(i);
    return out;
  }
  // Reads a stream to its end, or gives up as soon as it is too long.
  async function readAll(stream, max, tooLong){
    const reader = stream.getReader(), parts = [];
    let n = 0;
    for (;;){
      const { done, value } = await reader.read();
      if (done) break;
      n += value.length;
      if (n > max){ reader.cancel().catch(()=>{}); throw new Error(tooLong); }
      parts.push(value);
    }
    const out = new Uint8Array(n); let at = 0;
    for (const p of parts){ out.set(p, at); at += p.length; }
    return out;
  }

  // ---- the link format ----
  // "1." and then base64url of the raw deflate of {"t", "a", "m", "f"}. A file
  // that is no UTF-8 text stands in "f" as {"b": base64}.
  async function pack({ title, author, main, files }){
    const f = Object.create(null);
    for (const [name, bytes] of files){
      try { f[name] = strict.decode(bytes); } catch(e){ f[name] = { b:toBase64(bytes) }; }
    }
    const json = utf8(JSON.stringify({ t:title, a:author, m:main, f }));
    if (json.length > MAX_OPEN) throw new Error('These files are too large for a link.');
    const zipped = await readAll(new Blob([json]).stream().pipeThrough(new CompressionStream('deflate-raw')), Infinity, '');
    return '1.' + toBase64(zipped).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
  }
  // Answers {title, author, main, files: Map of name to bytes} or raises an
  // error whose text can be shown.
  async function unpack(data){
    if (data.length > MAX_LINK) throw new Error('The link is too long (' + numeral(data.length) + ' characters, at most ' + numeral(MAX_LINK) + ').');
    const m = /^(\d+)\.([A-Za-z0-9_-]+)$/.exec(data);
    if (!m) throw new Error('The link is damaged or was cut off.');
    if (m[1] !== '1') throw new Error('The link was made by a newer version of this page.');
    const tooLong = 'The program in the link is too large when unpacked.';
    let raw, json;
    try {
      raw = await readAll(new Blob([fromBase64(m[2].replace(/-/g, '+').replace(/_/g, '/'))]).stream()
        .pipeThrough(new DecompressionStream('deflate-raw')), MAX_OPEN, tooLong);
      json = JSON.parse(strict.decode(raw));
    } catch(e){
      throw new Error(e.message === tooLong ? tooLong : 'The link is damaged or was cut off.');
    }
    const isMap = o => !!o && typeof o === 'object' && !Array.isArray(o);
    if (!isMap(json) || !isMap(json.f)) throw new Error('The link holds no program.');
    const entries = Object.entries(json.f);
    if (!entries.length) throw new Error('The link holds no program.');
    if (entries.length > MAX_FILES) throw new Error('The link holds too many files.');
    const files = new Map(), folders = new Set();
    for (const [name, value] of entries){
      const bad = store.pathError(name);
      if (bad) throw new Error('The link holds a file name that is not allowed: ' + clean(name, 80));
      let bytes;
      if (typeof value === 'string') bytes = utf8(value);
      else {
        try { bytes = fromBase64(isMap(value) && typeof value.b === 'string' ? value.b : '?'); }
        catch(e){ throw new Error('The link is damaged or was cut off.'); }
      }
      files.set(name, bytes);
      for (let i = name.indexOf('/'); i >= 0; i = name.indexOf('/', i + 1)) folders.add(name.slice(0, i));
    }
    for (const f of folders) if (files.has(f)) throw new Error('The link uses one name for a file and a folder.');
    if (typeof json.m !== 'string' || !own(json.f, json.m)) throw new Error('The link does not name its main program.');
    return { title:clean(json.t, 100), author:clean(json.a, 60), main:json.m, files };
  }

  // ---- programs on another address ----
  // The address of a file page on GitHub or of a gist becomes the address of
  // the text itself. Answers {url, note} or raises an error to show.
  function rawAddress(text){
    let u;
    try { u = new URL(text.trim()); } catch(e){ throw new Error('Type a full address that starts with https://'); }
    if (u.protocol !== 'https:' && u.protocol !== 'http:') throw new Error('Only addresses with http:// or https:// can be used.');
    if (u.username || u.password) throw new Error('An address with a password in it cannot be used.');
    const parts = u.pathname.split('/').filter(Boolean);
    let note = '';
    if (/^(www\.)?github\.com$/i.test(u.hostname)){
      if (parts.length >= 5 && (parts[2] === 'blob' || parts[2] === 'raw'))
        u = new URL('https://raw.githubusercontent.com/' + [parts[0], parts[1], ...parts.slice(3)].join('/'));
      else throw new Error('Open the file itself on GitHub and take the address of that page.');
    } else if (/^gist\.github\.com$/i.test(u.hostname)){
      if (parts.length < 2) throw new Error('Take the address of the gist with the name of its owner in it: gist.github.com/name/...');
      if (parts[2] !== 'raw'){
        if (u.hash) note = 'The link opens the first file of the gist. For another file take the address behind its Raw button.';
        u = new URL('https://gist.githubusercontent.com/' + parts[0] + '/' + parts[1] + '/raw');
      } else u = new URL('https://gist.githubusercontent.com/' + parts.join('/'));
    }
    u.hash = '';
    return { url:u.href, note };
  }

  // The modules a program imports, comments and texts left out.
  function importsOf(src){
    const names = [];
    for (const line of src.split(/\r?\n/)){
      const m = /^\s*IMPORT\s+([^'"]+)/i.exec(line); if (!m) continue;
      for (const part of m[1].split(',')){ const n = /^\s*([A-Za-z_]\w*)/.exec(part); if (n) names.push(n[1]); }
    }
    return names;
  }

  async function fetchBytes(url){
    const stop = new AbortController(), clock = setTimeout(()=> stop.abort(), 15000);
    try {
      const r = await fetch(url, { cache:'no-store', credentials:'omit', referrerPolicy:'no-referrer', signal:stop.signal });
      if (!r.ok) throw Object.assign(new Error('The address answers with an error (' + r.status + ').'), { shown:true });
      const bytes = await readAll(r.body, MAX_FETCH, 'too long').catch(e =>{
        throw e.message === 'too long' ? Object.assign(new Error('The program at this address is too large (at most ' + sizeText(MAX_FETCH) + ').'), { shown:true }) : e; });
      return { bytes, url:r.url || url };
    } catch(e){
      if (e.shown) throw e;
      throw new Error('The program cannot be loaded: the address does not answer, or it does not let other pages read it.');
    } finally { clearTimeout(clock); }
  }
  const looksLikePage = t => /^\s*(<!doctype\s+html|<html)/i.test(t);
  // Loads a program and the modules beside it.
  async function fetchProgram(address){
    const { url } = rawAddress(address);
    const got = await fetchBytes(url);
    const text = new TextDecoder().decode(got.bytes);
    if (looksLikePage(text)) throw new Error('This address leads to a web page, not to a program.');
    let name = '';
    try { name = decodeURIComponent(new URL(got.url).pathname.split('/').pop()); } catch(e){}
    if (store.nameError(name) || !EXT.test(name)) name = 'main.jdb';
    const files = new Map([[name, got.bytes]]), missing = [];
    let level = importsOf(text);
    for (let depth = 0; depth < 3 && level.length; depth++){
      const next = [];
      for (const mod of level){
        const file = mod.toLowerCase() + '.jdb';
        if (files.has(file) || missing.includes(mod) || files.size > 20) continue;
        let found = null;
        for (const n of new Set([file, mod.toUpperCase() + '.jdb'])){
          try {
            const r = await fetchBytes(new URL(n, got.url).href);
            if (!looksLikePage(new TextDecoder().decode(r.bytes))){ found = r.bytes; break; }
          } catch(e){}
        }
        if (!found){ missing.push(mod); continue; }
        files.set(file, found);
        next.push(...importsOf(new TextDecoder().decode(found)));
      }
      level = next;
    }
    return { title:clean(name.replace(EXT, ''), 100), author:'', main:name, files, from:got.url, missing };
  }

  // ---- dialogs ----
  async function copyField(input){
    try { await navigator.clipboard.writeText(input.value); return true; } catch(e){}
    input.focus(); input.select();
    try { return document.execCommand('copy'); } catch(e){ return false; }
  }

  // ---- the start card ----
  const slot = document.getElementById('card-slot');
  function startCard(){
    const card = modal('jd-card', 'A program from a link');
    const title = el('h2', { text:'Reading the link ...' });
    const body = el('div', { class:'jd-card-body' });
    const status = el('p', { class:'jd-status', role:'status' });
    const buttons = el('div', { class:'jd-row' });
    card.append(title, body, status, buttons);
    slot.appendChild(card);
    card.showModal();

    let program = null, placed = false, ready = false;
    // Puts the program into /guest and into the editor, without running it.
    function place(){
      if (placed) return;
      placed = true;
      for (const [name, bytes] of program.files) store.write(store.root + '/' + name, bytes);
      const params = Object.fromEntries(new URLSearchParams(location.search));
      delete params.prog;
      params.__lang = navigator.language || 'en';
      ide.fs.writeFile('/url_params.json', JSON.stringify(params));
      ide.setProgram(new TextDecoder().decode(program.files.get(program.main)), store.root + '/' + program.main);
      showStrip();
    }
    // Under the menu bar for as long as the page is in guest mode.
    function showStrip(){
      if (store.quiet) return;
      slot.append(el('div', { class:'jd-strip' },
        el('span', { text:'From a link: ' + (program.title || program.main) + '. Nothing is kept here.' }),
        el('button', { type:'button', text:'Remix', onclick:e => remix(e.target, t =>{ store.note(t); }) }),
        el('button', { type:'button', text:'Leave', onclick:store.leaveGuest })));
      window.dispatchEvent(new Event('resize'));
    }
    async function remix(button, say){
      button.disabled = true;
      try {
        const files = new Map(program.files);
        if (placed){
          files.clear();
          for (const s of store.walk(store.root)) if (!s.dir) files.set(s.path.slice(store.root.length + 1), store.read(s.path));
          const open = store.path.startsWith(store.root + '/') ? store.path.slice(store.root.length + 1) : program.main;
          files.set(open, utf8(store.source));
        }
        await store.adopt(program.title || program.main.replace(EXT, ''), files, program.main);
      } catch(e){
        button.disabled = false;
        say('The browser did not keep the files (' + (e && e.message || 'refused') + '). Private windows and full storage do that.');
      }
    }
    const play = el('button', { type:'button', class:'run', text:'\u25B6 Play', onclick:()=>{ place(); card.close(); ide.runProgram(); } });
    const view = el('button', { type:'button', text:'View code', onclick:()=>{ place(); card.close(); ide.openEditor(); } });
    const mix = el('button', { type:'button', text:'Remix', onclick:()=> remix(mix, t =>{ status.textContent = t; }) });
    const leave = el('button', { type:'button', text:'Go to the editor', onclick:store.leaveGuest });
    // Esc: the program is there and waits for Run.
    card.addEventListener('close', ()=>{ if (!program) store.leaveGuest(); else if (ready) place(); });
    card.addEventListener('cancel', e =>{ if (program && !ready) e.preventDefault(); });

    function enable(){
      ready = !!program && started;
      play.disabled = view.disabled = !ready;
      if (!program) return;
      status.textContent = ready ? '' : 'The runtime is loading ...';
      if (ready) card.open ? play.focus() : place();
    }
    let started = false;
    store.ready.then(()=>{ started = true; enable(); });

    const isText = store.link.kind === 'data';
    (isText ? unpack(store.link.data) : fetchProgram(store.link.url)).then(p =>{
      program = p;
      title.textContent = p.title || 'A program without a title';
      let bytes = 0; for (const b of p.files.values()) bytes += b.length;
      if (p.author) body.append(el('p', { text:'by ' + p.author }));
      body.append(el('p', { class:'jd-dim', text:p.from ? 'From ' + clean(p.from, 300) : 'The program stands in the link itself.' }));
      body.append(el('details', null,
        el('summary', { text:count(p.files.size, 'file') + ', ' + sizeText(bytes) }),
        el('ul', null, ...[...p.files].map(([n, b])=> el('li', { text:n + ' (' + sizeText(b.length) + ')' })))));
      if (p.missing && p.missing.length) body.append(el('p', { class:'jd-warn', text:'Modules not found beside the program: ' + clean(p.missing.join(', '), 200) }));
      body.append(el('p', { class:'jd-dim', text:'Somebody else wrote this program. It runs apart from your files and cannot read them. Remix copies it into your files as a new project; there it can.' }));
      buttons.append(play, view, mix);
      enable();
    }).catch(e =>{
      title.textContent = 'This link cannot be opened';
      status.classList.add('jd-warn');
      status.textContent = e.message;
      buttons.append(leave); leave.focus();
    });
  }

  // ---- what a program needs ----
  // Lists the files beside a program: [{name, bytes, needed}], names relative
  // to the folder that is shared, and the name of the program among them.
  function gather(){
    const src = store.source, path = store.path;
    const program = utf8(src);
    if (!path) return { main:'main.jdb', files:[{ name:'main.jdb', bytes:program, needed:true }], src };
    const project = store.projectOf(path), folder = project || store.parent(path);
    const prefix = folder === '/' ? '/' : folder + '/', main = path.slice(prefix.length);
    // Outside a project only the files a program names are listed.
    const at = new Map();
    if (project) for (const s of store.walk(project)) { if (!s.dir) at.set(s.path.slice(prefix.length), s); }
    else for (const s of beside(folder)) at.set(s.path.slice(prefix.length), s);
    at.delete(main);
    const needed = new Set(), todo = [src];
    while (todo.length){
      const text = todo.pop();
      const mods = new Set(importsOf(text).map(n => n.toLowerCase() + '.jdb'));
      const quoted = [...text.matchAll(/"([^"\r\n]{1,200})"/g)].map(m => m[1].replace(/^\.\//, ''));
      for (const name of at.keys()){
        if (needed.has(name)) continue;
        const short = store.base(name);
        // A text may hold the name with its folder, or the folder is joined
        // to the name when the program runs.
        const isModule = mods.has(short.toLowerCase());
        if (!isModule && !quoted.some(q => q === name || q === short || q.endsWith('/' + short) || q === short.replace(/\.\w+$/, ''))) continue;
        needed.add(name);
        if (EXT.test(name)) todo.push(store.readText(at.get(name).path) || '');
      }
    }
    const files = [{ name:main, bytes:program, needed:true }];
    for (const name of [...at.keys()].sort())
      if (project || needed.has(name)) files.push({ name, bytes:null, path:at.get(name).path, size:at.get(name).size, needed:needed.has(name) });
    return { main, files, src };
  }
  function beside(folder){
    const out = [];
    let names = [];
    try { names = ide.fs.readdir(folder); } catch(e){}
    for (const n of names){ const s = store.stat((folder === '/' ? '' : folder) + '/' + n); if (s && !s.dir) out.push(s); }
    return out;
  }

  // ---- the Share dialog ----
  const page = ()=> location.origin + location.pathname;
  function openShare(){
    if (!ide.fs) return;
    const dlg = modal('jd-share', 'Share this program');
    const { main, files, src } = gather();
    const inProject = store.path && store.projectOf(store.path);
    const guess = inProject && inProject !== store.root ? store.base(inProject) : store.path ? store.base(main).replace(EXT, '') : '';
    let author = ''; try { author = localStorage.getItem('jdb_author') || ''; } catch(e){}

    const title = el('input', { type:'text', maxlength:'100', value:guess, placeholder:'Title' });
    const by = el('input', { type:'text', maxlength:'60', value:author, placeholder:'Your name, if you like' });
    const list = el('ul', { class:'jd-files' });
    const boxes = files.map(f =>{
      const box = el('input', { type:'checkbox', checked:f.needed, disabled:f.name === main });
      box.addEventListener('change', later);
      list.append(el('li', null, el('label', null, box,
        el('span', { class:'jd-name', text:f.name }),
        el('span', { class:'jd-dim', text:sizeText(f.bytes ? f.bytes.length : f.size) + (f.name === main ? ', the program' : '') }))));
      return box;
    });
    const out = el('input', { type:'text', class:'jd-link', 'aria-label':'The link' });
    out.readOnly = true;
    const status = el('p', { class:'jd-status', role:'status' });
    const copy = el('button', { type:'button', class:'run', text:'Copy link', disabled:true, onclick:async ()=>{
      say(await copyField(out) ? 'Copied. ' + lengthText : 'Copying was refused. Select the link and copy it by hand.'); } });
    const send = el('button', { type:'button', text:'Share ...', disabled:true, hidden:!navigator.share, onclick:()=>{
      navigator.share({ title:title.value || 'A jdBasic program', url:out.value }).catch(()=>{}); } });
    let turn = 0, timer = 0, lengthText = '';
    const say = (text, warn)=>{ status.textContent = text; status.classList.toggle('jd-warn', !!warn); };
    function later(){ clearTimeout(timer); timer = setTimeout(build, 150); }
    async function build(){
      const mine = ++turn;
      out.value = ''; copy.disabled = send.disabled = true;
      try {
        const picked = new Map();
        files.forEach((f, i)=>{ if (boxes[i].checked) picked.set(f.name, f.bytes || store.read(f.path)); });
        const data = await pack({ title:title.value.trim(), author:by.value.trim(), main, files:picked });
        if (mine !== turn) return;
        if (picked.size > MAX_FILES) throw new Error('A link holds at most ' + MAX_FILES + ' files.');
        const n = page().length + 3 + data.length;
        if (data.length > MAX_LINK){
          say('Too large for a link: ' + numeral(n) + ' characters, the limit is ' + numeral(MAX_LINK) + '. Untick files, or put the program on a web address and use the field below.', true);
          return;
        }
        out.value = page() + '#p=' + data;
        copy.disabled = send.disabled = false;
        const home = src.includes('/home/user') ? ' The program names /home/user, a folder that does not exist where a shared program runs. Use names without a folder.' : '';
        lengthText = 'The link has ' + numeral(n) + ' characters of at most ' + numeral(MAX_LINK) + '.' + (n > CHAT_LINK
          ? ' Many chat programs cut off links with more than about ' + numeral(CHAT_LINK) + ' characters: send it by e-mail, or untick files.' : '') + home;
        say(lengthText, n > CHAT_LINK || !!home);
      } catch(e){ if (mine === turn) say(typeof CompressionStream === 'undefined' ? 'This browser is too old to make a link.' : e.message, true); }
    }
    title.addEventListener('input', later);
    by.addEventListener('input', ()=>{ try { localStorage.setItem('jdb_author', by.value.trim()); } catch(e){} later(); });

    // A program that lies somewhere else.
    const address = el('input', { type:'url', placeholder:'https://github.com/...', 'aria-label':'Address of the program' });
    const link2 = el('input', { type:'text', class:'jd-link', 'aria-label':'Link to the program on another address' });
    link2.readOnly = true;
    const status2 = el('p', { class:'jd-status', role:'status' });
    const copy2 = el('button', { type:'button', text:'Copy link', disabled:true, onclick:async ()=>{
      status2.textContent = await copyField(link2) ? 'Copied.' : 'Copying was refused. Select the link and copy it by hand.'; } });
    address.addEventListener('input', ()=>{
      link2.value = ''; copy2.disabled = true; status2.textContent = ''; status2.classList.remove('jd-warn');
      if (!address.value.trim()) return;
      try {
        const { url, note } = rawAddress(address.value);
        link2.value = page() + '?prog=' + encodeURIComponent(url); copy2.disabled = false;
        const mixed = location.protocol === 'https:' && url.startsWith('http:');
        status2.textContent = mixed ? 'Browsers do not load an http:// address from this page. Use https://.' : note || 'Loads ' + url;
        status2.classList.toggle('jd-warn', mixed || !!note);
      } catch(e){ status2.textContent = e.message; status2.classList.add('jd-warn'); }
    });

    dlg.append(
      el('h2', { text:'Share this program' }),
      el('p', { class:'jd-dim', text:'The link carries the program itself. Nothing is uploaded: whoever has the link has the files ticked here.' }),
      el('label', { class:'jd-field' }, el('span', { text:'Title' }), title),
      el('label', { class:'jd-field' }, el('span', { text:'Author' }), by),
      el('fieldset', null, el('legend', { text:'Files in the link' }), list),
      out, status,
      el('div', { class:'jd-row' }, copy, send),
      el('details', { class:'jd-other' },
        el('summary', { text:'Link to a program on another address' }),
        el('p', { class:'jd-dim', text:'For programs on GitHub, in a gist or on any address that lets other pages read it.' }),
        address, link2, status2, el('div', { class:'jd-row' }, copy2)),
      el('div', { class:'jd-row jd-end' }, el('button', { type:'button', text:'Close', onclick:()=> dlg.close() })));
    dlg.addEventListener('close', ()=> dlg.remove());
    document.body.appendChild(dlg);
    dlg.showModal(); title.focus();
    build();
  }

  document.getElementById('toolbar-slot').appendChild(
    el('button', { type:'button', id:'share-open', text:'Share', title:'Make a link that carries this program', onclick:openShare }));
  if (store.guest) startCard();

  return { pack, unpack, rawAddress, gather, open:openShare };
})();
