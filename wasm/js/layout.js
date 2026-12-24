// The workspace: panels side by side, movable dividers, folding, the toolbar,
// the size of the picture, the welcome and questions asked in the page.
// A page opened with ?fs=1 keeps the plain full screen look and gets none of it.
const layout = (function(){
  const $ = id => document.getElementById(id);
  const fsMode = document.body.classList.contains('fs');
  const ws = $('workspace');
  const query = new URLSearchParams(location.search);
  const linked = query.has('prog') || location.hash.startsWith('#p=');
  const narrow = matchMedia('(max-width:760px), (max-height:480px) and (pointer:coarse)');

  // The terminal measures a character once, often before its font is there.
  // Naming the font anew makes it measure again.
  if (document.fonts && document.fonts.load) document.fonts.load("14px 'Fira Code'").then(()=> document.fonts.ready).then(()=>{
    ide.term.options.fontFamily = "'Fira Code',monospace";
    window.dispatchEvent(new Event('resize'));
  }).catch(()=>{});

  // ---- remembered places ----
  const KEY = 'jdb_layout';
  let saved = {};
  try { saved = JSON.parse(localStorage.getItem(KEY)) || {}; } catch(e){}
  function remember(part){
    Object.assign(saved, part);
    try { localStorage.setItem(KEY, JSON.stringify(saved)); } catch(e){}
  }

  // ---- questions and short messages ----
  function ask({ title, text, ok = 'OK', cancel = 'Cancel' }){
    return new Promise(answer=>{
      const d = document.createElement('dialog'); d.className = 'ask';
      const h = document.createElement('h2'); h.textContent = title;
      const p = document.createElement('div'); p.textContent = text;
      const row = document.createElement('div'); row.className = 'row';
      const no = document.createElement('button'); no.textContent = cancel;
      const yes = document.createElement('button'); yes.textContent = ok; yes.className = 'run';
      no.onclick = ()=> d.close(''); yes.onclick = ()=> d.close('ok');
      d.onclose = ()=>{ d.remove(); answer(d.returnValue === 'ok'); };
      row.append(no, yes); d.append(h, p, row); document.body.append(d);
      d.setAttribute('aria-label', title);
      d.showModal(); no.focus();
    });
  }

  // Whether the editor holds typed text that no file and no example has.
  // The files script says so with 'document'; without it, the text is
  // compared with the program that was set last.
  let edited = null, lastSet = ide.program;
  ide.on('document', d=>{ edited = !!d.edited;
    $('code-name').textContent = d.path ? d.path.replace(/^\/home\/user\//, '') + (d.edited ? ' *' : '') : ''; });
  ide.on('program', d=>{ lastSet = d.src; if (!d.path) $('code-name').textContent = ''; });
  function unsaved(){
    const text = ide.program;
    if (!text.trim() || text === lastSet) return false;
    return edited === null ? true : edited;
  }
  // Puts a program into the editor, after a question when typed text would go.
  async function replaceProgram(src, path, what){
    if (unsaved() && !await ask({ title:'Replace your program?',
        text:'The program in the editor has changes that are not saved. Opening ' + (what || 'another one') + ' replaces it.',
        ok:'Replace', cancel:'Keep mine' })) return false;
    ide.setProgram(src, path);
    return true;
  }

  const api = { ask, replaceProgram, unsaved, remember, narrow, linked, fs:fsMode,
    get saved(){ return saved; }, show(){}, isOpen(){ return false; }, tab(){}, run(){ return ide.runFromEditor(); } };
  if (fsMode) return api;

  // ---- the program is what the editor shows ----
  // The class 'open' and closeEditor belong to the editor as an overlay; here
  // the editor always shows, so the terminal keeps its keys.
  Object.defineProperty(ide, 'program', { configurable:true, enumerable:true,
    get:(old => ()=> ide.editor ? ide.editor.getValue() : old.call(ide))(Object.getOwnPropertyDescriptor(ide, 'program').get) });
  const closeOverlay = ide.closeEditor;
  ide.closeEditor = ()=>{};
  ide.openEditor = ()=>{ show('code', true); if (ide.editor) ide.editor.focus(); };
  ide.runProgram = ()=> run();
  let before = null;
  function onEditor(editor, monaco){
    // The same text again keeps cursor and undo.
    const set = editor.setValue.bind(editor);
    editor.setValue = v=>{
      const text = editor.getValue();
      if (v === text) return;
      before = text; setTimeout(()=>{ before = null; }, 0);
      set(v);
    };
    setTimeout(()=>{
      editor.addCommand(monaco.KeyCode.Escape, ()=>{
        for (const c of ['hideSuggestWidget', 'closeParameterHints', 'closeFindWidget', 'removeSecondaryCursors']) editor.trigger('keyboard', c, {});
      });
    }, 0);
  }
  if (ide.editor) onEditor(ide.editor, window.monaco); else ide.on('editor-ready', e=> onEditor(e.editor, e.monaco));
  // EDIT typed at the prompt opens the overlay with the program of the last
  // run. The text of the editor comes back and the cursor goes there.
  new MutationObserver(()=>{
    if (!$('editor-overlay').classList.contains('open')) return;
    if (before !== null) ide.editor.setValue(before);
    closeOverlay();
    ide.openEditor();
  }).observe($('editor-overlay'), { attributes:true, attributeFilter:['class'] });

  // ---- keys ----
  // ide.js gives the terminal the focus for every key that is not pressed in
  // the editor, a button or an input. A key pressed in another panel stays
  // there: the terminal takes no focus while that handler runs.
  let keyElsewhere = false;
  const focusTerm = ide.term.focus.bind(ide.term);
  ide.term.focus = ()=>{ if (!keyElsewhere) focusTerm(); };
  window.addEventListener('keydown', e=>{
    const t = e.target;
    keyElsewhere = t instanceof Element && t !== document.body && !t.closest('#term');
    const free = !ide.running || !gfxOpen() || !t.closest || !t.closest('#gfx-overlay');
    if (!free || e.ctrlKey || e.altKey || e.metaKey) return;
    if (e.key === 'F5'){ e.preventDefault(); e.stopPropagation(); keyElsewhere = false; run(); }
    else if (e.key === 'F6'){ e.preventDefault(); e.stopPropagation(); keyElsewhere = false; nextPanel(e.shiftKey ? -1 : 1); }
  }, true);
  document.addEventListener('keydown', ()=>{ keyElsewhere = false; }, true);
  // The graphics window listens on window. Keys typed into the editor, a
  // field or another panel end at the document and never reach the program.
  for (const type of ['keydown', 'keyup', 'keypress'])
    document.addEventListener(type, e=>{
      const t = e.target;
      if (t instanceof Element && t !== document.body && !t.closest('#gfx-overlay')) e.stopPropagation();
    });
  function nextPanel(step){
    const stops = [
      ['files-slot', ()=> $('files-slot').querySelector('button,input,[tabindex="0"]')],
      ['editor', ()=> ide.editor], ['term', ()=> gfxOpen() ? $('canvas') : ide.term],
      ['help-slot', ()=> $('help-slot').querySelector('input')], ['btn-run', ()=> $('btn-run')]
    ].filter(([id])=> $(id).offsetParent !== null || $(id).getClientRects().length);
    let at = stops.findIndex(([id])=> $(id).contains(document.activeElement));
    if (at < 0 && $('right').contains(document.activeElement)) at = stops.findIndex(([id])=> id === 'term');
    for (let i = 1; i <= stops.length; i++){
      const el = stops[(at + step * i + stops.length * 2) % stops.length][1]();
      if (el){ el.focus(); return; }
    }
  }

  // ---- panels ----
  const gfxOpen = ()=> $('gfx-overlay').classList.contains('open');
  const VIEWS = ['files', 'code', 'out', 'help'];
  const open = Object.assign({ files:true, code:true, out:true, help:false }, saved.open);
  let tabNow = 'code';
  const isOpen = v => narrow.matches ? tabNow === v : open[v];
  function apply(){
    for (const v of VIEWS){
      document.body.classList.toggle('no-' + v, !isOpen(v));
      $('view-' + v).setAttribute('aria-pressed', String(open[v]));
      for (const b of document.querySelectorAll('[data-tab="' + v + '"]')) b.setAttribute('aria-current', String(tabNow === v));
    }
    $('view-files').hidden = !$('files-slot').childElementCount;
    refit();
    ide.emit('layout', { open:VIEWS.filter(isOpen) });
  }
  function show(view, on = true){
    if (narrow.matches){ if (on) tab(view); return; }
    open[view] = on;
    if (!open.code && !open.out && !open.help) open.code = true;
    remember({ open:{ ...open } });
    apply();
  }
  function tab(view){ tabNow = view; apply(); }
  for (const v of VIEWS) $('view-' + v).onclick = ()=> show(v, !open[v]);
  for (const b of document.querySelectorAll('[data-tab]')) b.onclick = ()=> tab(b.dataset.tab);
  narrow.addEventListener('change', apply);
  new MutationObserver(()=>{ $('view-files').hidden = !$('files-slot').childElementCount; })
    .observe($('files-slot'), { childList:true });

  // The terminal measures itself on a resize of the window.
  let wanted = 0;
  function refit(){
    if (wanted) return;
    wanted = requestAnimationFrame(()=>{ wanted = 0;
      if ($('term').clientWidth && $('term').clientHeight) window.dispatchEvent(new Event('resize'));
      fitPicture(); });
  }
  if (window.ResizeObserver) new ResizeObserver(refit).observe($('term'));

  // ---- dividers ----
  // Each one sets a size: of the panel before it, or, for output and help,
  // of the panel behind it. Double click takes the size back.
  const SIZES = {
    files:{ el:'files-slot', css:'--w-files', min:120, max:()=> ws.clientWidth * .4 },
    right:{ el:'right', css:'--w-right', min:220, max:()=> ws.clientWidth - 200, behind:true },
    help:{ el:'help-slot', css:'--w-help', min:240, max:()=> ws.clientWidth * .6, behind:true },
    gfx:{ el:'gfx-overlay', css:'--h-gfx', min:120, max:()=> $('right').clientHeight - 100, tall:true }
  };
  saved.size = saved.size || {};
  function setSize(name, share){
    const s = SIZES[name];
    if (share == null){ delete saved.size[name]; ws.style.removeProperty(s.css); }
    else { saved.size[name] = share; ws.style.setProperty(s.css, (share * 100).toFixed(2) + '%'); }
  }
  for (const name in SIZES) if (saved.size[name] > 0 && saved.size[name] < 1) setSize(name, saved.size[name]);
  for (const bar of document.querySelectorAll('.divider')){
    const name = bar.dataset.size, s = SIZES[name];
    const total = ()=> s.tall ? $('right').clientHeight : ws.clientWidth;
    const now = ()=>{ const r = $(s.el).getBoundingClientRect(); return s.tall ? r.height : r.width; };
    const put = px =>{
      setSize(name, Math.max(s.min, Math.min(s.max(), px)) / total());
      bar.setAttribute('aria-valuenow', Math.round(saved.size[name] * 100));
      refit();
    };
    bar.setAttribute('aria-valuemin', '0'); bar.setAttribute('aria-valuemax', '100');
    bar.addEventListener('pointerdown', e=>{
      if (e.button) return;
      e.preventDefault(); bar.focus(); bar.setPointerCapture(e.pointerId);
      const from = s.tall ? e.clientY : e.clientX, size = now();
      bar.classList.add('drag'); document.body.classList.add('dragging');
      const move = m=>{ const d = (s.tall ? m.clientY : m.clientX) - from; put(size + (s.behind ? -d : d)); };
      const end = ()=>{ bar.classList.remove('drag'); document.body.classList.remove('dragging');
        bar.removeEventListener('pointermove', move); remember({}); refit(); };
      bar.addEventListener('pointermove', move);
      bar.addEventListener('lostpointercapture', end, { once:true });
    });
    bar.addEventListener('dblclick', ()=>{ setSize(name, null); remember({}); refit(); });
    bar.addEventListener('keydown', e=>{
      const dir = { ArrowLeft:-1, ArrowRight:1, ArrowUp:-1, ArrowDown:1 }[e.key];
      if (!dir || (s.tall ? /Left|Right/ : /Up|Down/).test(e.key)) return;
      e.preventDefault(); put(now() + dir * 24 * (s.behind ? -1 : 1)); remember({});
    });
  }

  // ---- the picture ----
  // The runtime maps the pointer through the box of the canvas, so that box
  // is the scaled picture and nothing around it.
  const canvas = $('canvas'), wrap = document.querySelector('.gfxwrap');
  function fitPicture(){
    const st = document.documentElement.style;
    if (!gfxOpen() || !canvas.width || !canvas.height || !wrap.clientWidth || !wrap.clientHeight) return;
    const cs = getComputedStyle(wrap);
    const w = wrap.clientWidth - parseFloat(cs.paddingLeft) - parseFloat(cs.paddingRight);
    const h = wrap.clientHeight - parseFloat(cs.paddingTop) - parseFloat(cs.paddingBottom);
    const s = Math.min(w / canvas.width, h / canvas.height);
    if (s <= 0) return;
    st.setProperty('--pic-w', Math.floor(canvas.width * s) + 'px');
    st.setProperty('--pic-h', Math.floor(canvas.height * s) + 'px');
  }
  // A new window is made while the box has the size the runtime gave it.
  function freePicture(){ for (const v of ['--pic-w', '--pic-h']) document.documentElement.style.removeProperty(v); }
  if (window.ResizeObserver) new ResizeObserver(fitPicture).observe(wrap);
  new MutationObserver(fitPicture).observe(canvas, { attributes:true, attributeFilter:['width', 'height'] });
  // Full screen: the picture and the touch pad fill the page. Where the
  // browser can give the page the whole display, it does that too.
  let real = false;
  function full(on){
    on = !!on && gfxOpen();
    if (on === document.body.classList.contains('full')) return;
    document.body.classList.toggle('full', on);
    const root = document.documentElement;
    if (on && root.requestFullscreen)
      root.requestFullscreen({ navigationUI:'hide' }).then(()=>{
        if (!document.body.classList.contains('full')){ document.exitFullscreen().catch(()=>{}); return; }
        real = true;
        // A phone turns the picture to its longer side.
        if (matchMedia('(pointer: coarse)').matches && screen.orientation && screen.orientation.lock)
          screen.orientation.lock(canvas.width >= canvas.height ? 'landscape' : 'portrait').catch(()=>{});
      }).catch(()=>{});
    if (!on && document.fullscreenElement) document.exitFullscreen().catch(()=>{});
    if (gfxOpen()) canvas.focus();
    refit();
  }
  document.addEventListener('fullscreenchange', ()=>{
    if (real && !document.fullscreenElement){ real = false; full(false); }
    refit();
  });
  $('btn-full').onclick = ()=> full(true);
  $('full-end').onclick = ()=> full(false);
  ide.on('gfx-open', ()=>{ hideWelcome(); if (narrow.matches) tab('out'); else if (!open.out) show('out');
    document.body.classList.add('gfx'); refit(); });
  ide.on('gfx-close', ()=>{ document.body.classList.remove('gfx'); freePicture(); full(false); refit(); });

  // ---- toolbar ----
  let starting = false;
  async function run(){
    if (ide.running || starting) return;
    hideWelcome();
    if (narrow.matches) tab('out'); else if (!open.out) show('out');
    // The panels take their places first, so that a program draws into a
    // terminal that keeps its size.
    ide.emit('before-run', { code:ide.program });
    starting = true;
    await new Promise(r => setTimeout(r, 80));
    starting = false;
    if (!ide.running) await ide.runFromEditor();
  }
  $('btn-run').onclick = run;
  $('btn-stop').hidden = !ide.stop;
  $('btn-stop').onclick = ()=>{ if (ide.stop) ide.stop(); };
  ide.on('run-start', ()=>{ freePicture(); $('btn-run').disabled = true; $('btn-stop').disabled = false; });
  ide.on('run-end', ()=>{ $('btn-run').disabled = false; $('btn-stop').disabled = true; });
  // Beside the picture, for the view that hides the toolbar.
  { const b = document.createElement('button'); b.textContent = '■ Stop'; b.className = 'stop narrow-only'; b.onclick = ()=> $('btn-stop').click(); $('btn-full').before(b); b.hidden = !ide.stop; }
  $('btn-examples').onclick = ()=> ide.emit('gallery', {});

  // ---- the welcome ----
  function hideWelcome(){ if ($('welcome').hidden) return; $('welcome').hidden = true; remember({ seen:true }); refit(); }
  if (!saved.seen && !linked){ $('welcome').hidden = false; tabNow = 'out'; }
  $('welcome-close').onclick = ()=>{ hideWelcome(); ide.term.focus(); };
  for (const b of document.querySelectorAll('#welcome [data-do]')) b.onclick = ()=>{
    const what = b.dataset.do;
    if (what !== 'help' || narrow.matches) hideWelcome();
    if (what === 'run') run(); else if (what === 'examples') ide.emit('gallery', {}); else show('help');
  };
  if (linked) tabNow = 'out';

  apply();
  return Object.assign(api, { show, isOpen, tab, run, refit, gfxOpen, full });
})();
