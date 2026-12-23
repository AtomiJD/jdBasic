// The guide to the editors and the language reference in the panel on the
// right: contents, builtins from A to Z, search, and one section at a time.
// The data comes from tools/gen_web_help.jdb.
const help = (function(){
  // A program asks for a section by writing its id to /help_request.txt.
  let showSection = null;
  setInterval(()=>{
    let id = '';
    try { id = ide.fs.readFile('/help_request.txt', { encoding:'utf8' }).trim(); ide.fs.unlink('/help_request.txt'); } catch(e){ return; }
    if (showSection) showSection(id);
  }, 200);
  // Without panels the help opens in a tab of its own.
  if (layout.fs){
    showSection = id => window.open('index.html?help=' + encodeURIComponent(id), '_blank', 'noopener');
    return null;
  }
  const box = document.getElementById('help-slot');
  const el = (tag, cls, text)=>{ const n = document.createElement(tag); if (cls) n.className = cls; if (text != null) n.textContent = text; return n; };
  const button = (text, title, fn, cls)=>{ const b = el('button', cls, text); b.type = 'button'; if (title){ b.title = title; b.setAttribute('aria-label', title); } b.onclick = fn; return b; };

  // ---- the frame ----
  const bar = el('div', 'ebar');
  const back = button('◀', 'Back', ()=> step(-1)), fwd = button('▶', 'Forward', ()=> step(1));
  const toIndex = button('Contents', '', ()=> go({ view:'index' })), toAz = button('A-Z', 'All commands from A to Z', ()=> go({ view:'az' }));
  const title = el('h2', 'pane-title', 'Help');
  bar.append(title, back, fwd, toIndex, toAz, el('span', 'spacer'), button('✕', 'Close the help', ()=>{ layout.narrow.matches ? layout.tab('code') : layout.show('help', false); }, 'help-close'));
  const find = el('input'); find.type = 'search'; find.id = 'help-find'; find.placeholder = 'Search the help';
  for (const [k, v] of Object.entries({ role:'combobox', 'aria-label':'Search the help', 'aria-expanded':'false', 'aria-controls':'help-hits',
    'aria-autocomplete':'list', autocomplete:'off', autocapitalize:'off', autocorrect:'off', spellcheck:'false', enterkeyhint:'search' })) find.setAttribute(k, v);
  const body = el('div'); body.id = 'help-body'; body.tabIndex = 0; body.setAttribute('role', 'region'); body.setAttribute('aria-label', 'Help text');
  const hits = el('div'); hits.id = 'help-hits'; hits.setAttribute('role', 'listbox'); hits.setAttribute('aria-label', 'Search results'); hits.hidden = true;
  box.append(bar, find, hits, body);

  // ---- the data ----
  let index = null, loading = null, texts = null, textLoading = null;
  const byId = new Map();
  // A failed load is tried again by the next call.
  function load(){
    return loading = loading || fetch('help/index.json', {cache:'no-cache'}).then(r=>{ if (!r.ok) throw new Error(r.status); return r.json(); }).then(d=>{
      for (const s of d.sections){ s.kids = []; byId.set(s.id, s); }
      for (const s of d.sections) if (byId.has(s.parent)) byId.get(s.parent).kids.push(s);
      return index = d;
    }).catch(e=>{ loading = null; throw e; });
  }
  function loadTexts(){
    return textLoading = textLoading || fetch('help/text.json', {cache:'no-cache'}).then(r=>{ if (!r.ok) throw new Error(r.status); return r.json(); }).then(d=>{
      delete d['']; return texts = Object.entries(d).map(([id, t])=> ({ id, t, low:t.toLowerCase() }));
    }).catch(e=>{ textLoading = null; throw e; });
  }
  // Why a section says nothing for the browser, '' when it does.
  function offNote(id){
    for (let s = byId.get(id); s; s = byId.get(s.parent)) if (s.off !== undefined) return s.off;
    return '';
  }
  const nameOff = n => index.names[n].off || offNote(index.names[n].id);
  const offTag = why =>{ const t = el('span', 'off', 'not in the browser'); t.title = why; return t; };
  function trail(id){
    const out = [];
    for (let s = byId.get((byId.get(id) || {}).parent); s; s = byId.get(s.parent)) out.unshift(s);
    return out;
  }

  // ---- back and forward ----
  let past = [], at = -1;
  function go(place){
    if (at >= 0) past[at].top = body.scrollTop;
    past = past.slice(0, at + 1).concat(place); at = past.length - 1;
    return draw();
  }
  function step(d){
    if (!past[at + d]) return;
    past[at].top = body.scrollTop; at += d; draw();
  }
  let drawing = 0;
  async function draw(){
    const p = past[at], turn = ++drawing;
    back.disabled = at <= 0; fwd.disabled = at >= past.length - 1;
    closeHits();
    toIndex.setAttribute('aria-pressed', String(p.view === 'index')); toAz.setAttribute('aria-pressed', String(p.view === 'az'));
    let html = '';
    try {
      await load();
      if (p.view === 'page'){
        const r = await fetch('help/s/' + encodeURIComponent(byId.get(p.id).page || p.id) + '.html', {cache:'no-cache'});
        if (!r.ok) throw new Error(r.status);
        html = await r.text();
      }
    } catch(e){
      if (turn !== drawing) return;
      body.replaceChildren(el('p', 'help-msg', 'The help could not be loaded. '), button('Try again', '', draw));
      return;
    }
    if (turn !== drawing) return;
    body.className = 'v-' + p.view;
    if (p.view === 'index') drawIndex(); else if (p.view === 'az') drawAz(); else drawPage(p, html);
    if (p.top !== undefined) body.scrollTop = p.top;
    else if (p.view !== 'page') body.scrollTop = 0;
  }

  // ---- contents ----
  const unfolded = new Set();
  function treeOf(list){
    const ul = el('ul');
    for (const s of list){
      const li = el('li'), row = el('div', 'row');
      const kids = s.kids.filter(k => k.level < 5);
      const name = button(s.title, '', ()=> openId(s.id), 'to');
      if (kids.length){
        const tw = button('', (unfolded.has(s.id) ? 'Fold ' : 'Unfold ') + s.title, ()=> fold(!unfolded.has(s.id)), 'twist');
        tw.tabIndex = -1;
        let sub = null;
        const fold = on =>{
          if (on) unfolded.add(s.id); else unfolded.delete(s.id);
          tw.setAttribute('aria-expanded', String(on)); name.setAttribute('aria-expanded', String(on));
          if (on && !sub) li.append(sub = treeOf(kids));
          if (sub) sub.hidden = !on;
        };
        name.fold = fold;
        row.append(tw); setTimeout(()=> fold(unfolded.has(s.id)), 0);
      } else row.append(el('span', 'twist'));
      row.append(name);
      if (s.off || (s.off === undefined && s.level === 2 && offNote(s.id))) row.append(offTag(offNote(s.id)));
      li.append(row); ul.append(li);
    }
    return ul;
  }
  function drawIndex(){ body.replaceChildren(treeOf(index.sections.filter(s => !byId.has(s.parent)))); }
  body.addEventListener('keydown', e=>{
    const t = e.target;
    if (!t.classList.contains('to')) return;
    const all = [...body.querySelectorAll('button.to')].filter(b => b.getClientRects().length), i = all.indexOf(t);
    let next = null;
    if (e.key === 'ArrowDown') next = all[i + 1];
    else if (e.key === 'ArrowUp') next = all[i - 1] || find;
    else if (e.key === 'ArrowRight' && t.fold) t.fold(true);
    else if (e.key === 'ArrowLeft'){
      if (t.fold && t.getAttribute('aria-expanded') === 'true') t.fold(false);
      else { const up = t.closest('ul').closest('li'); if (up) next = up.querySelector('button.to'); }
    } else return;
    e.preventDefault(); if (next) next.focus();
  });

  // ---- A to Z ----
  function drawAz(){
    const letters = el('div', 'letters'), out = [letters];
    const groups = new Map();
    for (const n of Object.keys(index.names).sort()){ if (!groups.has(n[0])) groups.set(n[0], []); groups.get(n[0]).push(n); }
    for (const [c, list] of groups){
      const h = el('h3', '', c), names = el('div', 'names');
      letters.append(button(c, 'Commands with ' + c, ()=> h.scrollIntoView()));
      for (const n of list){
        const why = nameOff(n), b = button(n, '', ()=> openName(n), why ? 'dim' : '');
        b.title = why ? why : index.names[n].text; names.append(b);
      }
      out.push(h, names);
    }
    const dim = el('p', 'help-msg', 'Names in grey do not exist in the browser.');
    body.replaceChildren(dim, ...out);
  }

  // ---- one section ----
  const inPage = id => body.querySelector('#hp-' + CSS.escape(id));
  function drawPage(p, html){
    const page = byId.get(p.id).page || p.id, sec = byId.get(page);
    const holder = el('article'); holder.innerHTML = html;
    for (const n of holder.querySelectorAll('[id]')) n.id = 'hp-' + n.id;
    const crumbs = el('div', 'crumbs');
    for (const s of trail(page)) crumbs.append(button(s.title, '', ()=> openId(s.id)), el('span', '', '/'));
    const why = offNote(page), parts = [];
    if (crumbs.childNodes.length) parts.push(crumbs);
    if (why){ const n = el('div', 'off-note'); n.append(el('b', '', 'Not in the browser. '), why); parts.push(n); }
    parts.push(holder);
    // Subsections with a file of their own are listed here.
    const more = sec.kids.filter(k => !k.page);
    if (more.length){
      const nav = el('div', 'more'); nav.append(el('h3', '', 'In this section'));
      for (const k of more){ const b = button(k.title, '', ()=> openId(k.id)); nav.append(b); if (k.off) b.append(offTag(k.off)); }
      parts.push(nav);
    }
    body.replaceChildren(...parts);
    for (const n of Object.keys(index.names)) if (index.names[n].off && inPage('n-' + n)) inPage('n-' + n).after(' ', offTag(index.names[n].off));
    for (const pre of holder.querySelectorAll('pre')) sample(pre, why);
    for (const t of holder.querySelectorAll('table')){ const w = el('div', 'wide'); t.replaceWith(w); w.append(t); }
    for (const a of holder.querySelectorAll('a[href]')) if (!a.getAttribute('href').startsWith('#')){ a.target = '_blank'; a.rel = 'noopener'; }
    if (p.words) mark(holder, p.words);
    if (p.top !== undefined) return;
    body.scrollTop = 0;
    const spot = p.name ? inPage('n-' + p.name) : null;
    let to = spot ? spot.closest('li,tr,p,h2,h3,h4,h5') : null;
    if (!to && p.words) { const base = inPage(p.id); to = [...holder.querySelectorAll('mark')].find(m => !base || base.compareDocumentPosition(m) & 4 || base.contains(m)); }
    if (!to && p.id !== page) to = inPage(p.id);
    if (to){
      if (spot) to.classList.add('hit');
      body.scrollTop += to.getBoundingClientRect().top - body.getBoundingClientRect().top - 12;
    }
  }
  body.addEventListener('click', e=>{
    const a = e.target.closest('a[href^="#"]');
    if (!a) return;
    e.preventDefault();
    const id = decodeURIComponent(a.getAttribute('href').slice(1));
    if (id === 'index-a-z') go({ view:'az' }); else if (id === 'contents') go({ view:'index' }); else openId(id);
  });
  // Marks the words in the text.
  function mark(root, words){
    const re = wordsRe(words), walk = document.createTreeWalker(root, NodeFilter.SHOW_TEXT), nodes = [];
    while (walk.nextNode()) nodes.push(walk.currentNode);
    for (const n of nodes){ re.lastIndex = 0; if (re.test(n.data)) n.replaceWith(marked(n.data, words)); }
  }
  const wordsRe = words => new RegExp(words.map(w => w.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')).sort((a, b)=> b.length - a.length).join('|'), 'gi');
  function marked(text, words){
    const out = document.createDocumentFragment(); let last = 0;
    if (words.length) for (const m of text.matchAll(wordsRe(words))){
      out.append(text.slice(last, m.index), el('mark', '', m[0])); last = m.index + m[0].length;
    }
    out.append(text.slice(last)); return out;
  }

  // ---- samples ----
  async function copy(text, b){
    let ok = true;
    try { await navigator.clipboard.writeText(text); }
    catch(e){
      const ta = el('textarea'); ta.value = text; ta.style.cssText = 'position:fixed;opacity:0'; document.body.append(ta);
      ta.select(); try { ok = document.execCommand('copy'); } catch(x){ ok = false; } ta.remove(); b.focus();
    }
    b.textContent = ok ? 'Copied' : 'Not copied'; setTimeout(()=>{ b.textContent = 'Copy'; }, 1500);
  }
  function sample(pre, why){
    const code = pre.querySelector('code'), text = pre.textContent.replace(/\n$/, '');
    const wrap = el('div', 'sample'), tools = el('div', 'tools');
    const cp = button('Copy', '', ()=> copy(text, cp)); tools.append(cp);
    if (code && code.classList.contains('language-basic')){
      if (!why) tools.append(button('Try', '', async ()=>{
        if (await layout.replaceProgram(text + '\n', undefined, 'this sample')){ layout.show('code'); if (ide.editor) ide.editor.focus(); }
      }, 'try'));
      if (window.monaco) monaco.editor.colorize(text, 'jdbasic', {}).then(h=>{ if (!code.querySelector('mark')) code.innerHTML = h; }).catch(()=>{});
    }
    pre.replaceWith(wrap); wrap.append(tools, pre); pre.tabIndex = 0;
  }

  // ---- search ----
  let picked = -1, asked = 0;
  function closeHits(){ hits.hidden = true; body.hidden = false; picked = -1; find.setAttribute('aria-expanded', 'false'); find.removeAttribute('aria-activedescendant'); }
  const wordsOf = q => q.toLowerCase().split(/\s+/).filter(Boolean);
  function row(name, info, why, words, run){
    const d = el('div', 'hit-row'); d.setAttribute('role', 'option'); d.id = 'hh-' + hits.querySelectorAll('.hit-row').length;
    const top = el('div', 'hit-name'); top.append(marked(name, words)); if (why) top.append(' ', offTag(why));
    const sub = el('div', 'hit-info'); sub.append(marked(info, words));
    d.append(top, sub); d.onclick = run; return d;
  }
  function group(name, rows){ if (rows.length) hits.append(el('div', 'hit-group', name)); for (const r of rows){ hits.append(r()); } }
  async function search(){
    const q = find.value.trim(), turn = ++asked;
    if (!q){ closeHits(); if (at < 0) go({ view:'index' }); return; }
    try { await load(); } catch(e){ hits.replaceChildren(el('p', 'help-msg', 'The help could not be loaded.')); hits.hidden = false; body.hidden = true; return; }
    if (turn !== asked) return;
    const words = wordsOf(q), Q = q.toUpperCase();
    const rank = n => n === Q ? 0 : n.replace(/\$$/, '') === Q ? 1 : n.startsWith(Q) ? 2 : n.split('.').some(p => p.startsWith(Q)) ? 3 : 4;
    const names = Object.keys(index.names).filter(n => words.every(w => n.toLowerCase().includes(w)))
      .sort((a, b)=> rank(a) - rank(b) || (a < b ? -1 : 1));
    const secs = index.sections.filter(s => words.every(w => s.title.toLowerCase().includes(w)));
    const paint = ()=>{
      hits.replaceChildren(); picked = -1;
      group('Commands', names.slice(0, 30).map(n => ()=> row(index.names[n].sig, index.names[n].text, nameOff(n), words, ()=> openName(n))));
      if (names.length > 30) hits.append(el('p', 'help-msg', (names.length - 30) + ' more commands match. Type more of the name.'));
      group('Sections', secs.slice(0, 20).map(s => ()=> row(s.title, trail(s.id).map(t => t.title).join(' / '), offNote(s.id), words, ()=> openId(s.id))));
      if (secs.length > 20) hits.append(el('p', 'help-msg', (secs.length - 20) + ' more sections match.'));
      if (texts){
        const found = [];
        for (const x of texts){
          if (!words.every(w => x.low.includes(w))) continue;
          let n = 0; for (let i = x.low.indexOf(words[0]); i >= 0 && n < 50; i = x.low.indexOf(words[0], i + 1)) n++;
          found.push({ x, n });
        }
        found.sort((a, b)=> !!offNote(a.x.id) - !!offNote(b.x.id) || b.n - a.n);
        group('In the text', found.slice(0, 40).map(({ x })=> ()=>{
          const i = Math.max(0, x.low.indexOf(words[0]) - 50);
          return row(byId.get(x.id).title, (i ? '... ' : '') + x.t.slice(i, i + 170) + ' ...', offNote(x.id), words, ()=> openId(x.id, words));
        }));
        if (found.length > 40) hits.append(el('p', 'help-msg', (found.length - 40) + ' more sections hold these words.'));
      } else hits.append(el('p', 'help-msg', 'Searching the text ...'));
      if (texts && !hits.querySelector('.hit-row')) hits.append(el('p', 'help-msg', 'Nothing found for "' + q + '".'));
      hits.hidden = false; body.hidden = true; find.setAttribute('aria-expanded', 'true');
      pick(0);
    };
    paint();
    if (!texts){
      try { await loadTexts(); } catch(e){ hits.append(el('p', 'help-msg', 'The full text could not be loaded.')); return; }
      if (turn === asked && !hits.hidden){ const keep = picked; paint(); pick(keep); }
    }
  }
  function pick(i){
    const rows = hits.querySelectorAll('.hit-row');
    if (!rows.length) return;
    picked = Math.max(0, Math.min(rows.length - 1, i));
    rows.forEach((r, k)=> r.setAttribute('aria-selected', String(k === picked)));
    rows[picked].scrollIntoView({ block:'nearest' });
    find.setAttribute('aria-activedescendant', rows[picked].id);
  }
  find.addEventListener('input', search);
  find.addEventListener('focus', ()=>{ load().catch(()=>{}); if (find.value.trim() && hits.hidden) search(); });
  find.addEventListener('keydown', e=>{
    if (e.key === 'Escape'){ if (find.value){ e.preventDefault(); find.value = ''; asked++; closeHits(); } return; }
    if (hits.hidden){
      if (e.key === 'ArrowDown'){ e.preventDefault(); (body.querySelector('button.to') || body).focus(); }
      return;
    }
    if (e.key === 'ArrowDown') pick(picked + 1); else if (e.key === 'ArrowUp') pick(picked - 1);
    else if (e.key === 'Enter'){ const r = hits.querySelectorAll('.hit-row')[picked]; if (r) r.click(); }
    else return;
    e.preventDefault();
  });

  // ---- entries from outside ----
  // Where a keyword is described that has no entry of its own.
  const TOPICS = { DIM:'variables-and-assignment', LET:'variables-and-assignment', AS:'data-types', CONST:'constants', STATIC:'static-local-variables',
    FUNC:'defining-func-and-sub', SUB:'defining-func-and-sub', ENDFUNC:'defining-func-and-sub', ENDSUB:'defining-func-and-sub', RETURN:'defining-func-and-sub', FUNCTION:'defining-func-and-sub',
    LAMBDA:'functional-syntax', AND:'logical-operators', OR:'logical-operators', NOT:'logical-operators', XOR:'logical-operators', ANDALSO:'logical-operators', ORELSE:'logical-operators',
    BAND:'bitwise-operators--operations', BOR:'bitwise-operators--operations', BXOR:'bitwise-operators--operations', BNOT:'bitwise-operators--operations', MOD:'operators',
    INTEGER:'data-types', DOUBLE:'data-types', STRING:'data-types', BOOLEAN:'data-types', TRUE:'data-types', FALSE:'data-types', MAP:'data-types', ENDENUM:'enumerations', ENDTEXT:'text--endtext-a-string-over-several-lines', THIS:'user-defined-types-typeendtype' };
  const ALSO = { THEN:'IF', ELSE:'IF', ELSEIF:'IF', ENDIF:'IF', NEXT:'FOR', TO:'FOR', STEP:'FOR', EACH:'FOR', IN:'FOR', LOOP:'DO', UNTIL:'DO', WEND:'WHILE',
    EXITFOR:'FOR', EXITDO:'DO', CONTINUEFOR:'FOR', CONTINUEDO:'DO' };
  const loaded = ()=> index ? null : load();
  async function openId(id, words){ await loaded(); if (byId.has(id)){ find.value = words ? find.value : ''; return go({ view:'page', id, words }); } }
  async function openName(n){ await loaded(); if (!index.names[n]) return; find.value = ''; return go({ view:'page', id:index.names[n].id, name:n }); }
  function nameFor(word){
    const w = word.toUpperCase();
    for (const n of [w, w + '$', ALSO[w]]) if (n && index.names[n]) return n;
    return '';
  }
  // The entry of a word: a builtin, a keyword, else a search for it.
  async function openWord(word){
    layout.show('help');
    try { await load(); } catch(e){ return go({ view:'index' }); }
    const n = nameFor(word);
    if (n) return openName(n);
    if (TOPICS[word.toUpperCase()]) return openId(TOPICS[word.toUpperCase()]);
    if (at < 0) await go({ view:'index' });
    find.value = word; find.focus(); return search();
  }
  const WORD = /[A-Za-z_][\w.]*\$?/g;
  // The word at the cursor; none in the text of a TEXT block, and the TEXT that
  // opens one is described with ENDTEXT.
  function wordAt(){
    const ed = ide.editor, pos = ed && ed.getPosition(); if (!pos) return '';
    const kind = ide.textLines(ed.getValue()).get(pos.lineNumber);
    if (kind === 'text') return '';
    for (const m of ed.getModel().getLineContent(pos.lineNumber).matchAll(WORD))
      if (m.index <= pos.column - 1 && pos.column - 1 <= m.index + m[0].length) return kind === 'head' && /^text$/i.test(m[0]) ? 'ENDTEXT' : m[0];
    return '';
  }
  window.addEventListener('keydown', e=>{
    if (e.key !== 'F1' || e.ctrlKey || e.altKey || e.metaKey) return;
    const t = e.target;
    if (ide.running && layout.gfxOpen() && t.closest && t.closest('#gfx-overlay')) return;
    e.preventDefault(); e.stopPropagation();
    const word = t.closest && t.closest('#editor') ? wordAt() : '';
    if (word) openWord(word); else { layout.show('help'); find.focus(); find.select(); }
  }, true);
  ide.on('layout', ({ open })=>{ if (open.includes('help') && at < 0) go({ view:'index' }); });
  showSection = id =>{ layout.show('help'); openId(id); };
  const wanted = new URLSearchParams(location.search).get('help');
  if (wanted) showSection(wanted);
  else if (layout.isOpen('help')) go({ view:'index' });

  return { load, openWord, openId, openName, nameFor, offNote, nameOff, get index(){ return index; } };
})();
