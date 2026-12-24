// What a phone or tablet needs: a pad for programs that read keys, a row of
// the keys a phone keyboard hides, and a page as high as what the keyboard
// leaves free.
const touch = (function(){
  if (layout.fs) return null;
  const right = document.getElementById('right'), canvas = document.getElementById('canvas');
  const coarse = matchMedia('(pointer: coarse)');
  let touched = coarse.matches;
  const el = (tag, cls, text)=>{ const n = document.createElement(tag); if (cls) n.className = cls; if (text != null) n.textContent = text; return n; };

  // ---- keys to the program ----
  // code, key and keyCode as a keyboard sends them; term is what the same
  // key puts into the terminal.
  const KEYS = {
    Up:{ code:'ArrowUp', key:'ArrowUp', keyCode:38, term:'\x1b[A' }, Down:{ code:'ArrowDown', key:'ArrowDown', keyCode:40, term:'\x1b[B' },
    Left:{ code:'ArrowLeft', key:'ArrowLeft', keyCode:37, term:'\x1b[D' }, Right:{ code:'ArrowRight', key:'ArrowRight', keyCode:39, term:'\x1b[C' },
    Space:{ code:'Space', key:' ', keyCode:32, term:' ' }, Enter:{ code:'Enter', key:'Enter', keyCode:13, term:'\r' },
    Esc:{ code:'Escape', key:'Escape', keyCode:27, term:'\x1b' }
  };
  function keyOf(name){
    if (KEYS[name]) return KEYS[name];
    const c = name.toLowerCase(), digit = /\d/.test(c);
    return { code:(digit ? 'Digit' : 'Key') + name.toUpperCase(), key:c, keyCode:name.toUpperCase().charCodeAt(0), term:c };
  }
  function send(type, k, repeat){
    const e = new KeyboardEvent(type, { code:k.code, key:k.key, keyCode:k.keyCode, which:k.keyCode, repeat:!!repeat, bubbles:true, cancelable:true });
    // Not every browser takes keyCode from the constructor.
    if (e.keyCode !== k.keyCode) for (const p of ['keyCode', 'which']) Object.defineProperty(e, p, { get:()=> k.keyCode });
    canvas.dispatchEvent(e);
  }
  const held = new Map();   // key name -> {k, count, timer, gfx}
  function press(name){
    const h = held.get(name);
    if (h){ h.count++; return; }
    const k = keyOf(name), gfx = layout.gfxOpen(), now = { k, count:1, gfx, timer:0 };
    held.set(name, now);
    const out = again =>{ if (gfx) send('keydown', k, again); else if (ide.running) ide.term.input(k.term); };
    out(false);
    now.timer = setTimeout(function more(){ out(true); now.timer = setTimeout(more, 70); }, 350);
  }
  function release(name){
    const h = held.get(name);
    if (!h || --h.count > 0) return;
    held.delete(name); clearTimeout(h.timer);
    if (h.gfx) send('keyup', h.k);
  }
  function releaseAll(){ for (const [n, h] of [...held]){ h.count = 1; release(n); } }

  // ---- what a program reads ----
  // Read from its source: whether it wants keys, whether it handles the
  // pointer itself, which direction keys it knows and which others.
  function reads(code){
    const src = code.split('\n').map(l => l.replace(/^((?:[^"']|"[^"]*")*)'.*$/, '$1')).join('\n');
    const keys = /KEYDOWN|INKEY\$|WAITKEY\$|KEYSTATE|POLLEVENT/i.test(src);
    const pointer = /GFX\.MOUSE|"MOUSE(DOWN|UP|MOVE)"|\bGUI\.|\bTOUCH/i.test(src);
    const has = c => new RegExp('"' + c + '"', 'i').test(src);
    const arrows = /\b27[3-6]\b/.test(src) || (has('left') && has('right')) || (has('up') && has('down'));
    const letters = has('w') && has('a') && has('s') && has('d');
    const dirs = letters && !arrows ? { Up:'W', Down:'S', Left:'A', Right:'D' } : { Up:'Up', Down:'Down', Left:'Left', Right:'Right' };
    const found = [];
    const add = k =>{ if (!found.includes(k)) found.push(k); };
    if (has(' ') || has('space')) add('Space');
    if (has('return') || has('enter')) add('Enter');
    for (const m of src.matchAll(/(?:=|CASE|KEYSTATE\()\s*"([a-z0-9])"/gi)){ const c = m[1].toUpperCase(); if (!(letters && 'WASD'.includes(c))) add(c); }
    if (found.length < 2) add('Space');
    if (found.length < 2) add('Enter');
    return { keys, pointer, dirs, big:found.slice(0, 2), small:found.slice(2, 6).concat('Esc') };
  }

  // ---- the pad ----
  const pad = el('div'); pad.id = 'pad'; pad.hidden = true; pad.setAttribute('aria-hidden', 'true');
  const cross = el('div', 'cross'), small = el('div', 'small'), big = el('div', 'big');
  for (const [d, t] of [['Up', '▲'], ['Left', '◀'], ['Right', '▶'], ['Down', '▼']]) cross.append(el('span', 'dir ' + d, t));
  pad.append(cross, small, big); right.append(pad);
  let info = null;
  // The cross follows the finger: the direction is where it is, seen from the
  // middle, with diagonals.
  const fingers = new Map();
  function steer(e){
    const r = cross.getBoundingClientRect(), x = (e.clientX - r.left) / r.width * 2 - 1, y = (e.clientY - r.top) / r.height * 2 - 1;
    const want = new Set();
    if (Math.hypot(x, y) > .22){
      const a = Math.abs(x), b = Math.abs(y);
      if (a > b * .45) want.add(x < 0 ? 'Left' : 'Right');
      if (b > a * .45) want.add(y < 0 ? 'Up' : 'Down');
    }
    const have = fingers.get(e.pointerId) || new Set();
    for (const d of have) if (!want.has(d)) release(info.dirs[d]);
    for (const d of want) if (!have.has(d)) press(info.dirs[d]);
    fingers.set(e.pointerId, want);
    const all = new Set([...fingers.values()].flatMap(s => [...s]));
    for (const d of ['Up', 'Down', 'Left', 'Right']) cross.querySelector('.' + d).classList.toggle('on', all.has(d));
  }
  function letGo(e){
    for (const d of fingers.get(e.pointerId) || []) release(info.dirs[d]);
    fingers.delete(e.pointerId);
    if (!fingers.size) for (const d of cross.children) d.classList.remove('on');
  }
  cross.addEventListener('pointerdown', e=>{ try { cross.setPointerCapture(e.pointerId); } catch(x){} steer(e); });
  cross.addEventListener('pointermove', e=>{ if (fingers.has(e.pointerId)) steer(e); });
  for (const t of ['pointerup', 'pointercancel', 'lostpointercapture']) cross.addEventListener(t, letGo);
  function padButton(name){
    const b = el('span', 'key', name); let by = null;
    b.addEventListener('pointerdown', e=>{ if (by !== null) return; by = e.pointerId; try { b.setPointerCapture(by); } catch(x){} b.classList.add('on'); press(name); });
    const up = e=>{ if (e.pointerId !== by) return; by = null; b.classList.remove('on'); release(name); };
    for (const t of ['pointerup', 'pointercancel', 'lostpointercapture']) b.addEventListener(t, up);
    return b;
  }
  // Focus and the phone keyboard stay as they are; no menu on a long press.
  for (const t of ['touchstart', 'mousedown', 'contextmenu']) pad.addEventListener(t, e=> e.preventDefault(), { passive:false });

  const toggles = [document.getElementById('btn-pad'), document.getElementById('full-pad')];
  { const b = el('button', '', 'Pad'); b.title = 'Show or hide the touch pad'; document.querySelector('.term-bar .spacer').after(b); toggles.push(b); }
  // For this run: null leaves it to what the program reads.
  let choice = null;
  const wantPad = ()=> touched && !!info && (choice !== null ? choice : info.keys && !info.pointer && layout.saved.pad !== false);
  function drawPad(){
    const on = wantPad();
    if (on === pad.hidden){
      pad.hidden = !on; if (!on) releaseAll();
      document.body.classList.toggle('pad', on); layout.refit();
    }
    for (const b of toggles){ b.hidden = !touched || !info; b.setAttribute('aria-pressed', String(on)); }
  }
  for (const b of toggles) b.onclick = ()=>{ choice = pad.hidden; if (info.keys && !info.pointer) layout.remember({ pad:choice }); drawPad(); };
  function prepare(code){
    if (info && info.code === code) return;
    info = reads(code); info.code = code; choice = null;
    small.replaceChildren(...info.small.map(padButton)); big.replaceChildren(...info.big.map(padButton));
    pad.classList.toggle('many', info.small.length > 2);
    drawPad(); fitFont();
  }
  // Text games draw on 25 rows. Beside the pad they fit in smaller letters.
  const SIZE = ide.term.options.fontSize;
  function fitFont(){
    const h = document.getElementById('term').clientHeight, cell = SIZE * 1.4;
    const small = info && !pad.hidden && layout.narrow.matches && h > 0 && h < cell * 25;
    ide.term.options.fontSize = small ? Math.max(9, Math.floor(h / 25 / 1.4)) : SIZE;
    layout.refit();
  }
  ide.on('before-run', ({ code })=> prepare(code));
  ide.on('run-start', ({ code })=>{
    prepare(code); drawPad();
    // A text program that reads keys gets them from the pad, not from the
    // phone keyboard.
    setTimeout(()=>{
      if (!pad.hidden && document.activeElement && document.activeElement.closest('#term')) document.activeElement.blur();
    }, 0);
  });
  ide.on('run-end', ()=>{ info = null; drawPad(); fitFont(); });
  ide.on('gfx-open', ()=>{ releaseAll(); setTimeout(()=>{ drawPad(); drawRow(); }, 0); });
  ide.on('gfx-close', ()=> setTimeout(drawRow, 0));
  window.addEventListener('blur', releaseAll);
  document.addEventListener('visibilitychange', releaseAll);
  drawPad();

  // ---- the row of special keys ----
  const row = el('div'); row.id = 'key-row'; row.hidden = true; row.setAttribute('role', 'toolbar'); row.setAttribute('aria-label', 'Special keys');
  const ARROWS = { '←':['cursorLeft', '\x1b[D'], '→':['cursorRight', '\x1b[C'], '↑':['cursorUp', '\x1b[A'], '↓':['cursorDown', '\x1b[B'] };
  const suggesting = ()=> !!document.querySelector('#editor .suggest-widget.visible');
  let place = null;
  function type(k){
    const ed = ide.editor;
    if (place === 'editor'){
      const run = c => ed.trigger('keyboard', c, {});
      if (k === 'TAB') run(suggesting() ? 'acceptSelectedSuggestion' : 'tab');
      else if (ARROWS[k]) run(suggesting() && k === '↑' ? 'selectPrevSuggestion' : suggesting() && k === '↓' ? 'selectNextSuggestion' : ARROWS[k][0]);
      else ed.trigger('keyboard', 'type', { text:k });
    } else ide.term.input(k === 'TAB' ? (ide.running ? '\t' : '    ') : ARROWS[k] ? ARROWS[k][1] : k);
  }
  const NAMES = { '←':'Left', '→':'Right', '↑':'Up', '↓':'Down', TAB:'Tab', '"':'Quote', "'":'Apostrophe' };
  for (const k of ['TAB', '"', '(', ')', '$', '=', ':', "'", '←', '↑', '↓', '→', '{', '}', '[', ']']){
    const b = el('button', '', k); b.type = 'button'; b.tabIndex = -1; if (NAMES[k]) b.setAttribute('aria-label', NAMES[k]);
    b.addEventListener('pointerdown', e=> e.preventDefault()); b.addEventListener('mousedown', e=> e.preventDefault());
    b.addEventListener('click', ()=> type(k));
    row.append(b);
  }
  document.getElementById('phone-tabs').before(row);
  function drawRow(){
    const a = document.activeElement;
    place = a && a.tagName === 'TEXTAREA' ? (a.closest('#editor') ? 'editor' : a.closest('#term') ? 'term' : null) : null;
    // Under the picture on a phone there is no terminal to type into.
    row.hidden = !touched || !place || (place === 'term' && !document.getElementById('term').clientHeight);
    document.body.classList.toggle('keys', !row.hidden);
  }
  document.addEventListener('focusin', drawRow); document.addEventListener('focusout', ()=> setTimeout(drawRow, 0));
  window.addEventListener('pointerdown', e=>{ if (e.pointerType === 'touch' && !touched){ touched = true; drawPad(); drawRow(); } }, true);
  coarse.addEventListener('change', ()=>{ touched = coarse.matches; drawPad(); drawRow(); });

  // ---- the height the phone keyboard leaves ----
  const vv = window.visualViewport;
  function fitHeight(){
    const up = touched && vv && vv.scale < 1.05 && window.innerHeight - vv.height > 120;
    document.body.classList.toggle('keyboard', !!up);
    document.body.style.height = up ? vv.height + 'px' : '';
    if (up) window.scrollTo(0, 0);
  }
  if (vv) vv.addEventListener('resize', fitHeight);

  drawRow();
  return { reads, get padOpen(){ return !pad.hidden; } };
})();
