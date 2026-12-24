const ide = (function(){
  let editor=null, term=null, fit=null, Mod=null, ready=false;
  let editorOpen=false, running=false;
  // Events other scripts of the page listen to; the list is in wasm/CONTRACT.md.
  const listeners = {};
  function on(name, fn){ (listeners[name] = listeners[name] || []).push(fn); }
  function emit(name, data){ for (const fn of listeners[name] || []){ try { fn(data); } catch(e){ console.error(name, e); } } }
  // Checks that must finish before the program of the address starts.
  const beforeStart = [];
  const beforeRun = [];
  let preparing = false;   // the steps of beforeRun are at work
  let inputResolver=null;   // INPUT line-read mode (Asyncify)
  let keyQueue=[];   // text-mode KEYDOWN / INKEY$ keys, drained by the runtime
  const history=[]; let hpos=0;
  const PROMPT='\x1b[38;2;0;255;65m>\x1b[0m ';
  const SAMPLE =
    'PRINT "Hello from jdBasic!"\n' +
    'FOR i = 1 TO 5\n' +
    '    PRINT i, " squared is ", i * i\n' +
    'NEXT i\n';
  let program = SAMPLE;
  // The folder of the loaded program; a run starts there so IMPORT finds
  // the modules beside it (/music/score.jdb, /lessons/mathx.jdb).
  let progDir = '/';
  // The REPL's own folder: CD changes it, and DIR, LOAD, SAVE and typed
  // statements resolve against it.
  let cwd = '/';
  function dirOf(p){ const i = p.lastIndexOf('/'); return i > 0 ? p.substring(0, i) : '/'; }
  function resolvePath(p, from = cwd){
    const out = [];
    for (const s of (p.startsWith('/') ? p : from + '/' + p).split('/')){
      if (!s || s === '.') continue;
      if (s === '..') out.pop(); else out.push(s);
    }
    return '/' + out.join('/');
  }
  function isFolder(p){ try { return Mod.FS.isDir(Mod.FS.stat(p).mode); } catch(e){ return false; } }
  // A folder named at the prompt: below the current one, else below the root,
  // where the lessons and the songs are. '' when there is none.
  const findFolder = p=> [resolvePath(p), resolvePath(p, '/')].find(isFolder) || '';
  // A program from a link runs here, so it gets less than the visitor's own.
  const inGuestMode = ()=> typeof store !== 'undefined' && !!store.guest;

  // jdBasic keywords - shared by the Monaco highlighter and the LIST colorizer.
  const KEYWORDS = ['PRINT','FOR','TO','STEP','NEXT','IF','THEN','ELSE','ELSEIF','ENDIF','END',
    'WHILE','WEND','DO','LOOP','UNTIL','FUNC','SUB','ENDFUNC','ENDSUB','RETURN','DIM','LET','AS',
    'GOTO','GOSUB','EXIT','EXITFOR','EXITDO','EXITFUNC','EXITSUB','EXITSWITCH','CONTINUEFOR','CONTINUEDO','SELECT','CASE',
    'SWITCH','DEFAULT','IMPORT','EXPORT','MODULE','AND','OR','NOT','XOR','MOD','ANDALSO','ORELSE',
    'TRUE','FALSE','ON','CALL','STOP','RESUME','SLEEP','OPTION','TRY','CATCH','THROW','TYPE',
    'ENDTYPE','ENDTEXT','EACH','IN','BY','REM','CONST','STATIC'];
  const KW = new Set(KEYWORDS);
  // TEXT name$ ... ENDTEXT is a string over several lines. TEXT with anything
  // else behind it is the drawing statement.
  const TEXT_HEAD = /^\s*TEXT\s+[A-Z_][A-Z0-9_]*\$?\s*('[^]*)?$/i, TEXT_END = /^\s*ENDTEXT\s*('[^]*)?$/i;
  // The lines of the blocks in src, counted from 1: 'head', 'text' or 'end'.
  function textLines(src){
    const kinds = new Map(); let open = false;
    src.split('\n').forEach((l, i)=>{
      if (open){ open = !TEXT_END.test(l); kinds.set(i + 1, open ? 'text' : 'end'); }
      else if (TEXT_HEAD.test(l)){ open = true; kinds.set(i + 1, 'head'); }
    });
    return kinds;
  }
  // ANSI colors so LIST output is highlighted like the editor.
  const C = { kw:'\x1b[38;2;255;46;151m', str:'\x1b[38;2;0;229;255m',
              com:'\x1b[38;2;95;174;111m', num:'\x1b[38;2;255;176;0m', rst:'\x1b[0m' };
  function hlLine(line){
    let out=''; const re=/("(?:[^"]*)")|('.*$)|([A-Za-z_][A-Za-z0-9_.$]*)|(\d+\.?\d*)|([\s\S])/g; let m;
    while((m=re.exec(line))!==null){
      if(m[1]) out+=C.str+m[1]+C.rst;
      else if(m[2]){ out+=C.com+m[2]+C.rst; break; }
      else if(m[3]) out+=(KW.has(m[3].toUpperCase())?C.kw+m[3]+C.rst:m[3]);
      else if(m[4]) out+=C.num+m[4]+C.rst;
      else out+=m[0];
    }
    return out;
  }
  function hlProgram(src){ return src.split('\n').map(hlLine).join('\r\n'); }

  // ---- LOAD / SAVE / DIR over the in-browser MEMFS (operate on the editor
  //      program, so they stay consistent with RUN / EDIT / LIST) ----
  function fnameOf(cmd){ const m = cmd.match(/^\w+\s+"?([^"]+?)"?\s*$/); return m ? m[1].trim() : ''; }
  // DIR lists the programs and folders of the current folder, DIR folder another one
  function listFiles(cmd){
    const arg = fnameOf(cmd || '').replace(/\/+$/, '');
    const dir = arg ? findFolder(arg) || resolvePath(arg) : cwd;
    const pre = arg ? arg + '/' : '';
    try {
      const all = Mod.FS.readdir(dir).filter(f=> f !== '.' && f !== '..');
      const sub = f=> (dir === '/' ? '' : dir) + '/' + f;
      const dirs = all.filter(f=> isFolder(sub(f)) && !(dir === '/' && /^(dev|proc|tmp|home)$/.test(f))).sort();
      const fs = all.filter(f=>/\.(jdb|bas)$/i.test(f)).sort();
      term.write('\r\n\x1b[2m' + dir + '  (LOAD "' + pre + 'name" then RUN):\x1b[0m\r\n');
      if (dir !== '/') term.write('  \x1b[36m../\x1b[0m   (CD ' + pre + '..)\r\n');
      if (!fs.length && !dirs.length) term.write('  (none)\r\n');
      dirs.forEach(f=> term.write('  \x1b[36m' + f + '/\x1b[0m   (CD ' + pre + f + ')\r\n'));
      fs.forEach(f=> term.write('  ' + f + '\r\n'));
    } catch(e){ term.write('\r\n\x1b[31mno folder ' + (arg || dir) + '\x1b[0m\r\n'); }
    prompt();
  }
  // CD folder, quoted or not; CD alone shows the current folder
  function changeDir(cmd){
    const arg = fnameOf(cmd);
    if (arg){
      const d = findFolder(arg);
      if (!d){ term.write('\r\n\x1b[31mno folder ' + arg + '\x1b[0m'); prompt(); return; }
      cwd = d;
    }
    term.write('\r\n' + cwd); prompt();
  }
  function readMaybe(p){ try{ return Mod.FS.readFile(p,{encoding:'utf8'}); }catch(e){ return null; } }
  function loadProgram(cmd){
    let n = fnameOf(cmd); if(!n){ term.write('\r\nusage: LOAD name'); prompt(); return; }
    // Below the current folder first, then below the root.
    let base = '', data = null;
    for (const p of [resolvePath(n), resolvePath(n, '/')]){
      for (const q of /\.\w+$/.test(p) ? [p] : [p, p + '.jdb']){
        data = readMaybe(q); if (data !== null){ base = q; break; }
      }
      if (data !== null) break;
    }
    if(data===null){ term.write('\r\n\x1b[31mcannot load '+n+'\x1b[0m'); prompt(); return; }
    program = data; if(editor) editor.setValue(program);
    progDir = dirOf(base);
    emit("program", {src:program, path:base});
    term.write('\r\n\x1b[32mloaded '+base+' ('+program.split('\n').length+' lines). RUN or EDIT.\x1b[0m');
    prompt();
  }
  function newProgram(){ program=''; progDir=cwd; if(editor) editor.setValue(''); emit("program", {src:'', path:''});
    term.write('\r\n\x1b[32mnew program\x1b[0m'); prompt(); }
  function saveProgram(cmd){
    let n = fnameOf(cmd); if(!n){ term.write('\r\nusage: SAVE "name.jdb"'); prompt(); return; }
    if(!/\.\w+$/.test(n)) n += '.jdb';
    n = resolvePath(n);
    const src = program;
    try {
      Mod.FS.writeFile(n, src); progDir = dirOf(n);
      term.write('\r\n\x1b[32msaved '+n+'\x1b[0m');
      emit("program", {src, path:n});
    } catch(e){ term.write('\r\n\x1b[31mcannot save '+n+'\x1b[0m'); }
    prompt();
  }

  function setStatus(t,c){ const s=document.getElementById('status');
    s.textContent=t; s.style.color=c||'var(--mut)'; }

  // ---- terminal ----
  term = new Terminal({
    fontFamily:"'Fira Code', monospace", fontSize:14, cursorBlink:true, convertEol:true,
    theme:{ background:'#050805', foreground:'#33ff6a', cursor:'#00FF41',
            green:'#00FF41', cyan:'#00e5ff', magenta:'#ff2e97', red:'#ff4141',
            yellow:'#ffb000', blue:'#adc7ff' }
  });
  fit = new FitAddon.FitAddon(); term.loadAddon(fit);
  term.open(document.getElementById('term')); fit.fit(); term.focus();
  // The web font (Fira Code) loads asynchronously, but xterm measures its
  // fixed cell grid at open() time. If the font is not ready yet, glyphs
  // later render at a slightly different width and columns drift (a grid
  // game's borders "swim"). Re-raster and re-fit once the font has loaded.
  if (document.fonts && document.fonts.load){
    document.fonts.load("14px 'Fira Code'").then(()=>document.fonts.ready).then(()=>{
      try{ if(term.clearTextureAtlas) term.clearTextureAtlas();
           fit.fit(); term.refresh(0, term.rows-1); }catch(e){}
    }).catch(()=>{});
  }
  // Keep the terminal focused so typing works immediately (and after clicks).
  document.getElementById('term').addEventListener('mousedown', ()=>{ if(!editorOpen) term.focus(); });
  window.addEventListener('resize', ()=>{ try{ fit.fit(); }catch(e){} });
  // Monaco loads asynchronously and grabs focus when its editor is created,
  // so a single focus() right after load doesn't stick. Re-assert focus a few
  // times (and once Monaco has settled) so typing works on a fresh page.
  // An open graphics window keeps the keys: its program reads them through SDL.
  const gfxOpen = ()=> document.getElementById('gfx-overlay').classList.contains('open');
  function focusTerm(){ if(!editorOpen && !running && !gfxOpen()){ try{ term.focus(); }catch(e){} } }
  document.addEventListener('focusin', (e)=>{
    // While the program waits for INPUT the terminal takes the keys.
    if (gfxOpen() && !inputResolver && e.target && e.target.closest && e.target.closest('#term'))
      setTimeout(()=>{ try{ document.getElementById('canvas').focus(); }catch(e){} }, 0);
  }, true);
  [0,60,300,900].forEach(ms=> setTimeout(focusTerm, ms));
  // Safety net: a key that belongs to no part of the page focuses the terminal.
  document.addEventListener('keydown', (e)=>{
    if (editorOpen || running || gfxOpen() || e.target !== document.body) return;
    focusTerm();
  }, true);
  // The prompt is "> ", so a REPL line starts in column 2.
  function prompt(){ term.write('\r\n' + PROMPT); edReset(); ed.x0 = 2; }

  // Phone keyboards autocorrect straight quotes into smart quotes and
  // spaces into NBSP - normalize them back so typed code lexes the same
  // as desktop input.
  function plainInput(s){
    return s.replace(/[“”„‟«»]/g, '"')
            .replace(/[‘’‚‛]/g, "'")
            .replace(/ /g, ' ');
  }
  // The lines of a TEXT block stay as they stand.
  function normalizeInput(s){
    const plain = plainInput(s), kinds = textLines(plain);
    if (!kinds.size) return plain;
    const raw = s.split('\n');
    return plain.split('\n').map((l, i)=> kinds.get(i + 1) === 'text' ? raw[i] : l).join('\n');
  }

  async function processLine(line){
    const t = normalizeInput(line).trim();
    if (t === ''){ prompt(); return; }
    if (history[history.length-1] !== t) history.push(t);
    hpos = history.length;
    const up = t.toUpperCase();
    // The overlay gives the prompt back when it closes.
    if (up === 'EDIT'){ if (!chromeless()) prompt(); api.openEditor(); return; }
    if (up === 'RUN'){ api.runProgram(); return; }
    if (up === 'LIST'){ term.write('\r\n');
      if (Mod && program) Mod.ccall('jdb_list','void',['string'],[program]);
      else term.write('No program loaded.\r\n');
      prompt(); return; }
    if (up === 'CLS' || up === 'CLEAR'){ term.clear(); prompt(); return; }
    if (up === 'NEW'){ newProgram(); return; }
    if (up === 'DIR' || up === 'FILES' || up.indexOf('DIR ') === 0){ listFiles(t); return; }
    // A bare word after CD is a folder name; CD with an expression
    // (CD dir$) goes to the runtime.
    if (up === 'CD' || /^CD\s+("[^"]*"|[\w.\/-]+)$/i.test(t)){ changeDir(t); return; }
    if (up.indexOf('LOAD') === 0){ loadProgram(t); return; }
    if (up.indexOf('SAVE') === 0){ saveProgram(t); return; }
    if (running){ term.write("\r\na program is running"); return; }
    await runCode(t, cwd, true);
    try { cwd = Mod.FS.cwd(); } catch(e){}
    prompt();
  }
  // {async:true} returns a promise that resolves when jdb_run FULLY returns -
  // including after the Asyncify suspends of a SLEEP/graphics loop. running
  // gates terminal input while a program (e.g. a game) owns the canvas.
  // keep: the code sees the variables, functions and TYPEs of the run before,
  // as a line typed at the prompt does. Without it the code starts clean, and
  // an error in it is told as run-error.
  let runDone = null;   // resolves when the running program has ended
  async function runCode(code, dir = progDir, keep = false){
    code = normalizeInput(code);
    if (!ready){ term.write('\r\nruntime not ready'); return; }
    if (running || preparing){ term.write("\r\na program is running"); return; }
    if (!keep && beforeRun.length){
      preparing = true;
      try { for (const step of beforeRun) if (await step({code, dir}) === false) return; }
      finally { preparing = false; }
    }
    keyQueue.length = 0;   // drop keys left over from the previous run
    try { Mod.FS.chdir(dir); } catch(e){ Mod.FS.chdir('/'); }
    running = true; tellErrors = !keep;
    let ended; runDone = new Promise(res=>{ ended = res; });
    emit("run-start", {code, dir});
    try { await Mod.ccall('jdb_run','void',['string','number'],[code, keep ? 0 : 1],{async:true}); }
    catch(e){
      const text = 'The runtime failed: ' + (e && e.message || e);
      console.error(e);
      try { Mod._jdb_abandon(); } catch(x){}
      term.write('\x1b[31m' + text + '\x1b[0m\r\n'); runError(text, 0, '');
    }
    flushText();
    running = false; emit("run-end", {}); ended();
  }
  let tellErrors = false;
  function runError(message, line, file){ if (tellErrors) emit("run-error", {message, line, file}); }

  // Ends the running program; it says "Break at line N". Resolves when the
  // program has ended, at once when none runs.
  function stop(){
    if (!running || !Mod) return Promise.resolve();
    Mod._jdb_break();
    if (Mod.jdbAbort) Mod.jdbAbort();       // a request the program waits for
    if (inputResolver){ const r = inputResolver; inputResolver = null; edReset(); r(''); }
    return runDone;
  }

  // Reads and compiles src without running it. Answers [{message, line, file}],
  // empty when it is fine; the runtime stops at the first error, so there is
  // one at most. line is 0 when it is not known, file names the imported
  // module the error is in. Answers [] while a program runs.
  function check(src, dir = progDir){
    if (!ready || !Mod || running) return [];
    const back = Mod.FS.cwd();
    try { Mod.FS.chdir(dir); } catch(e){}
    let text = '';
    try { text = Mod.ccall('jdb_check','string',['string'],[normalizeInput(src)]); }
    finally { try { Mod.FS.chdir(back); } catch(e){} }
    if (!text) return [];
    const [line, file, ...rest] = text.split('\n');
    return [{message: rest.join('\n'), line: +line, file}];
  }

  // When the runtime asks for INPUT, the terminal collects one line and the
  // jdbReadLine promise resolves it (Asyncify resumes the program).
  function inputData(d){
    edFeed(d, line=>{ const r=inputResolver; inputResolver=null;
      if (gfxOpen()) document.getElementById('canvas').focus();
      r(line); });
  }

  // One input line with a cursor, shared by the REPL prompt and INPUT. x0 is
  // the column the line starts in, read at the first key once the prompt is
  // on screen; row is the cursor's row below the line's first row.
  const ed = { buf:'', cur:0, x0:-1, row:0 };
  function edReset(){ ed.buf=''; ed.cur=0; ed.x0=-1; ed.row=0; }
  function edRender(){
    const cols = term.cols, b = ed.buf;
    let s = (ed.row > 0 ? '\x1b[' + ed.row + 'A' : '') + '\r' +
            (ed.x0 > 0 ? '\x1b[' + ed.x0 + 'C' : '') + '\x1b[J' + b;
    const end = ed.x0 + b.length;
    // A line that fills the last column leaves the cursor on that row.
    const endRow = (b.length && end % cols === 0) ? end / cols - 1 : Math.floor(end / cols);
    if (ed.cur === b.length) ed.row = endRow;
    else {
      const pos = ed.x0 + ed.cur, r = Math.floor(pos / cols), c = pos % cols;
      s += '\r' + (endRow > r ? '\x1b[' + (endRow - r) + 'A' : '') + (c ? '\x1b[' + c + 'C' : '');
      ed.row = r;
    }
    term.write(s);
  }
  function edSet(b, c){
    if (ed.x0 < 0) ed.x0 = Math.min(term.buffer.active.cursorX, term.cols - 1);
    ed.buf = b; ed.cur = c; edRender();
  }
  function edInsert(s){ edSet(ed.buf.slice(0, ed.cur) + s + ed.buf.slice(ed.cur), ed.cur + s.length); }
  // Puts the cursor behind the line and hands the text over.
  function edTake(){
    if (ed.cur !== ed.buf.length) edSet(ed.buf, ed.buf.length);
    const s = ed.buf; edReset(); return s;
  }
  const isWordCh = ch=> /[A-Za-z0-9_$]/.test(ch);
  function wordLeft(i){ const b = ed.buf;
    while (i > 0 && !isWordCh(b[i-1])) i--;
    while (i > 0 && isWordCh(b[i-1])) i--;
    return i; }
  function wordRight(i){ const b = ed.buf;
    while (i < b.length && !isWordCh(b[i])) i++;
    while (i < b.length && isWordCh(b[i])) i++;
    return i; }
  // What xterm sends for the editing keys (normal and application cursor
  // mode, Ctrl and Alt variants, and the readline control keys).
  const EDIT_KEYS = {
    '\x1b[D':'left', '\x1bOD':'left', '\x1b[C':'right', '\x1bOC':'right',
    '\x1b[1;5D':'wleft', '\x1b[1;3D':'wleft', '\x1bb':'wleft',
    '\x1b[1;5C':'wright', '\x1b[1;3C':'wright', '\x1bf':'wright',
    '\x1b[H':'home', '\x1bOH':'home', '\x1b[1~':'home', '\x01':'home',
    '\x1b[F':'end', '\x1bOF':'end', '\x1b[4~':'end', '\x05':'end',
    '\x7f':'bs', '\x08':'wbs', '\x17':'wbs', '\x1b\x7f':'wbs',
    '\x1b[3~':'del', '\x04':'del', '\x1b[3;5~':'wdel', '\x1bd':'wdel',
    '\x15':'kill_left', '\x0b':'kill_right', '\x1b':'clear'
  };
  function edKey(d){
    const k = EDIT_KEYS[d]; if (!k) return false;
    const b = ed.buf; let c = ed.cur, nb = b;
    switch (k){
      case 'left': c = Math.max(0, c - 1); break;
      case 'right': c = Math.min(b.length, c + 1); break;
      case 'wleft': c = wordLeft(c); break;
      case 'wright': c = wordRight(c); break;
      case 'home': c = 0; break;
      case 'end': c = b.length; break;
      case 'bs': if (c > 0){ nb = b.slice(0, c - 1) + b.slice(c); c--; } break;
      case 'wbs': { const w = wordLeft(c); nb = b.slice(0, w) + b.slice(c); c = w; break; }
      case 'del': nb = b.slice(0, c) + b.slice(c + 1); break;
      case 'wdel': nb = b.slice(0, c) + b.slice(wordRight(c)); break;
      case 'kill_left': nb = b.slice(c); c = 0; break;
      case 'kill_right': nb = b.slice(0, c); break;
      case 'clear': nb = ''; c = 0; break;
    }
    if (nb !== b || c !== ed.cur) edSet(nb, c);
    return true;
  }
  // Typed or pasted text; onLine gets each finished line.
  function edFeed(d, onLine){
    if (edKey(d)) return;
    if (d.charCodeAt(0) === 27) return;   // other escape sequences
    let run = '';
    for (const ch of d){
      if (ch === '\r'){
        if (run){ edInsert(run); run = ''; }
        const line = edTake(); term.write('\r\n'); onLine(line);
      } else if (ch.charCodeAt(0) >= 32) run += ch;
    }
    if (run) edInsert(run);
  }
  // While a program runs, terminal keystrokes feed the program's key queue
  // (text-mode ON "KEYDOWN" / INKEY$ / WAITKEY$). Arrow keys map to the codes
  // the games expect; everything else queues its byte value.
  function pushKeys(d){
    if (d === '\x1b[A'){ keyQueue.push(273); return; } // up
    if (d === '\x1b[B'){ keyQueue.push(274); return; } // down
    if (d === '\x1b[C'){ keyQueue.push(275); return; } // right
    if (d === '\x1b[D'){ keyQueue.push(276); return; } // left
    for (const ch of d) keyQueue.push(ch.charCodeAt(0) & 0xFF);
  }
  // Clipboard. Ctrl+C copies the selection (execCommand fallback, since the
  // async clipboard API is blocked on insecure LAN origins); without a
  // selection it still sends ^C. Ctrl+V returns false so xterm does NOT eat
  // the key - the browser's native paste then fires xterm's own paste handler
  // (the same path the right-click menu uses), which feeds term.onData.
  function execCopy(t){
    const ta=document.createElement('textarea'); ta.value=t;
    ta.style.position='fixed'; ta.style.opacity='0'; document.body.appendChild(ta);
    ta.focus(); ta.select();
    try{ document.execCommand('copy'); }catch(e){}
    document.body.removeChild(ta); term.focus();
  }
  function copyText(t){
    if (navigator.clipboard && window.isSecureContext) navigator.clipboard.writeText(t).catch(()=>execCopy(t));
    else execCopy(t);
  }
  term.attachCustomKeyEventHandler((e)=>{
    if (e.type !== 'keydown') return true;
    const ctrl = (e.ctrlKey || e.metaKey) && !e.altKey;
    if (!ctrl) return true;
    if (e.code==='KeyC' || e.key==='c' || e.key==='C'){
      if (term.hasSelection && term.hasSelection()){
        copyText(term.getSelection());
        if (term.clearSelection) term.clearSelection();
        return false;
      }
      return true;  // no selection: let ^C through
    }
    if (e.code==='KeyV' || e.key==='v' || e.key==='V') return false;
    return true;
  });
  term.onData(d=>{
    if (editorOpen) return;
    if (d === '\x03' && running){ stop(); return; }
    if (inputResolver){ inputData(d); return; }
    if (running){ pushKeys(d); return; }
    if (d === '\x1b[A' || d === '\x1bOA'){ // up
      if (hpos>0){ hpos--; replaceLine(history[hpos]||''); } return; }
    if (d === '\x1b[B' || d === '\x1bOB'){ // down
      if (hpos<history.length){ hpos++; replaceLine(history[hpos]||''); } return; }
    if (d === '\x03'){ edTake(); term.write('^C'); prompt(); return; }
    edFeed(d, processLine);
  });
  function replaceLine(s){ edSet(s, s.length); }

  // ---- monaco (the EDIT editor) ----
  require.config({ paths:{ vs:'vendor/monaco/vs' }});
  require(['vs/editor/editor.main'], function(){
    monaco.languages.register({ id:'jdbasic' });
    monaco.languages.setMonarchTokensProvider('jdbasic', {
      ignoreCase:true, keywords:KEYWORDS,
      tokenizer:{
        root:[
          [/^(\s*)(text)(\s+)([a-z_][a-z0-9_]*\$?)(\s*)('.*)$/, ['', 'keyword', '', { token:'identifier', next:'@text' }, '', 'comment']],
          [/^(\s*)(text)(\s+)([a-z_][a-z0-9_]*\$?)(\s*)$/, ['', 'keyword', '', { token:'identifier', next:'@text' }, '']],
          [/'.*$/, 'comment'],
          [/"/, { token:'string', next:'@str' }],
          [/\b\d+(\.\d+)?\b/, 'number'],
          [/[A-Za-z_][A-Za-z0-9_.]*\$?/, { cases:{ '@keywords':'keyword', '@default':'identifier' } }],
          [/[-+*/\\^=<>:;,(){}\[\]]/, 'operator']
        ],
        text:[
          [/^(\s*)(endtext)(?=\s*(?:'.*)?$)/, ['', { token:'keyword', next:'@pop' }]],
          [/.+$/, 'string']
        ],
        str:[ [/[^"]+/, 'string'], [/"/, { token:'string', next:'@pop' }] ]
      }
    });
    monaco.editor.defineTheme('phosphor', {
      base:'vs-dark', inherit:true,
      rules:[
        {token:'keyword', foreground:'ff2e97', fontStyle:'bold'},
        {token:'string', foreground:'ffb000'},
        {token:'comment', foreground:'5fae6f', fontStyle:'italic'},
        {token:'number', foreground:'ffd700'},
        {token:'operator', foreground:'5fae6f'},
        {token:'identifier', foreground:'00e5ff'}
      ],
      colors:{ 'editor.background':'#0a0e0c', 'editor.foreground':'#33ff6a',
        'editorCursor.foreground':'#00FF41', 'editorLineNumber.foreground':'#2a5c35',
        'editor.lineHighlightBackground':'#0c1410' }
    });
    editor = monaco.editor.create(document.getElementById('editor'), {
      value: program, language:'jdbasic', theme:'phosphor',
      fontFamily:"'Fira Code', monospace", fontSize:14, minimap:{enabled:false},
      scrollBeyondLastLine:false, automaticLayout:true, tabSize:4
    });
    // The program is what the editor shows, for LIST and Run as well.
    editor.onDidChangeModelContent(()=>{ program = editor.getValue({ lineEnding:'\n' }); });
    emit("editor-ready", {editor, monaco});
    editor.addCommand(monaco.KeyCode.F5, ()=>api.runFromEditor());
    if (chromeless()) editor.addCommand(monaco.KeyCode.Escape, ()=>api.closeEditor());
    focusTerm();   // Monaco grabs focus on create; hand it back to the REPL
  });

  // A page opened with ?fs=1 has no panels: there the editor is an overlay.
  // Otherwise it always shows and only takes the keys.
  const chromeless = ()=> document.body.classList.contains('fs');
  function openEditor(){
    if (!chromeless()){ if (editor) editor.focus(); return; }
    document.getElementById('editor-overlay').classList.add('open');
    editorOpen = true;
    if (editor) setTimeout(()=>editor.focus(), 30);
  }

  // The runtime writes bytes. Text in a program is UTF-8, while CHR$(200) is
  // the single byte 0xC8 and stands for the Latin-1 glyph of that number. So a
  // valid UTF-8 sequence becomes its character and any other byte the glyph
  // of its value.
  let tail = [];   // the start of a sequence whose rest has not come yet
  let tailTimer = 0;
  // How many bytes a sequence that starts with b has; 0: b starts none.
  const seqLen = b=> b < 0x80 ? 1 : b < 0xC2 ? 0 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : b < 0xF5 ? 4 : 0;
  function goesOn(first, n, b){   // b may stand at place n of the sequence
    if (n === 1){
      if (first === 0xE0) return b >= 0xA0 && b < 0xC0;
      if (first === 0xED) return b >= 0x80 && b < 0xA0;
      if (first === 0xF0) return b >= 0x90 && b < 0xC0;
      if (first === 0xF4) return b >= 0x80 && b < 0x90;
    }
    return b >= 0x80 && b < 0xC0;
  }
  function decodeText(bytes){
    let u8 = bytes;
    if (tail.length){ u8 = new Uint8Array(tail.length + bytes.length); u8.set(tail); u8.set(bytes, tail.length); tail = []; }
    let s = '';
    for (let i = 0; i < u8.length; ){
      const n = seqLen(u8[i]);
      let k = 1;
      while (k < n && i + k < u8.length && goesOn(u8[i], k, u8[i + k])) k++;
      if (n > 1 && k < n && i + k === u8.length){ tail = Array.from(u8.subarray(i)); break; }
      if (n > 1 && k === n){
        let c = u8[i] & (0x7F >> n);
        for (let j = 1; j < n; j++) c = c << 6 | (u8[i + j] & 0x3F);
        s += String.fromCodePoint(c); i += n;
      } else { s += String.fromCharCode(u8[i]); i++; }
    }
    return s;
  }
  function flushText(){
    clearTimeout(tailTimer);
    if (!tail.length) return;
    const s = String.fromCharCode(...tail); tail = []; term.write(s);
  }
  function writeBytes(bytes){
    if (!tail.length && bytes.every(b=> b < 0x80)){ term.write(bytes); return; }
    const s = decodeText(bytes);
    if (s) term.write(s);
    // A byte that may start a sequence is shown when nothing follows it soon.
    clearTimeout(tailTimer);
    if (tail.length) tailTimer = setTimeout(flushText, 100);
  }

  // ---- graphics canvas (revealed when the program calls SCREEN) ----
  // A shared game link should fill the phone, but CSS alone cannot: max-width
  // /max-height never scale a canvas UP past its own pixel size, and a
  // percentage width stops preserving the aspect ratio (the picture stretches).
  // So the fit is computed here, where the SCREEN size is known. The element
  // box stays exactly the scaled picture - the runtime maps pointer events
  // through that box, and any letterbox inside it would offset every tap.
  function fitCanvas(){
    const c = document.getElementById('canvas');
    if (!document.body.classList.contains('fs')) { c.style.width=''; c.style.height=''; return; }
    const box = c.parentElement;
    if (!c.width || !c.height || !box.clientWidth) return;
    const s = Math.min(box.clientWidth / c.width, box.clientHeight / c.height);
    c.style.width  = Math.floor(c.width  * s) + 'px';
    c.style.height = Math.floor(c.height * s) + 'px';
    // a portrait picture that ends up under half the viewport width is a
    // phone held the wrong way round, not a layout to live with. On a
    // desktop it is neither: a window is resized, not turned, so the
    // message would be an instruction nobody there can follow.
    const turn = document.getElementById('turn');
    const handheld = matchMedia('(pointer: coarse)').matches;
    const wrong = handheld && c.height > c.width && (c.width * s) < box.clientWidth * 0.55;
    turn.classList.toggle('show', wrong);
  }
  function showGfx(){ emit("gfx-open", {}); document.getElementById('gfx-overlay').classList.add('open');
    const c=document.getElementById('canvas');
    requestAnimationFrame(fitCanvas);
    setTimeout(()=>{ try{c.focus();}catch(e){} fitCanvas(); },20); }
  function hideGfx(){ emit("gfx-close", {}); document.getElementById('gfx-overlay').classList.remove('open');
    try{ term.focus(); }catch(e){} }
  // The box this fits into keeps moving on a phone: the address bar slides
  // away, the keyboard comes and goes, the device turns. A window resize
  // event covers none of that reliably on iOS - the box simply changes size
  // without one, and the canvas keeps a size measured against a viewport
  // that no longer exists (which leaves a margin on all four sides instead
  // of one). Watching the box itself is the only account that cannot go
  // stale; the events below are the fallback where that is missing.
  // A ResizeObserver runs after layout and before paint, so the fit is
  // corrected in the same frame the box changes and nothing stale is ever
  // shown. The rest is fallback: a size left over from a bigger box does
  // not merely sit wrong, it gets clamped per axis by the max-width and
  // max-height above, and that stretches the picture.
  if (window.ResizeObserver)
    new ResizeObserver(fitCanvas).observe(document.querySelector('.gfxwrap'));
  window.addEventListener('resize', fitCanvas);
  window.addEventListener('orientationchange', ()=> setTimeout(fitCanvas, 200));
  if (window.visualViewport){
    visualViewport.addEventListener('resize', fitCanvas);
    visualViewport.addEventListener('scroll', fitCanvas);
  }
  setInterval(()=>{ if (document.getElementById('gfx-overlay').classList.contains('open')) fitCanvas(); }, 1000);

  // ?fs=1 hides the page chrome so the canvas gets the whole viewport
  if (new URLSearchParams(location.search).get('fs'))
    document.body.classList.add('fs');
  {
    const l = new URLSearchParams(location.search).get('lang') || navigator.language || 'de';
    document.getElementById('turntext').textContent =
      l.slice(0,2) === 'de' ? 'Bitte das Geraet hochkant halten' : 'Please hold the device upright';
  }

  // ---- URL auto-start: ?prog=<name-or-url>[&mode=run|load] ----
  // Lets a shared link open the playground with a program preloaded and
  // (default) already running - no typing needed on a phone.
  let autoDone=false;
  // A shared program may IMPORT modules. They are not in MEMFS unless the
  // build embedded them, so pull each one over HTTP next to the program
  // and drop it at the FS root where IMPORT resolves. Follows the
  // imports of imports, two levels deep.
  async function fetchImports(src, depth){
    if (depth > 2) return;
    const names = [...src.matchAll(/^\s*IMPORT\s+([A-Za-z_]\w*)/gmi)].map(m=>m[1]);
    for (const n of names) {
      const file = n.toLowerCase() + '.jdb';
      if (readMaybe('/'+file) !== null) continue;
      try {
        const r = await fetch(file, {cache:'no-store'});
        if (!r.ok) continue;
        const mod = normalizeInput(await r.text());
        Mod.FS.writeFile('/'+file, mod);
        term.write('\r\n\x1b[2mmodule '+file+'\x1b[0m');
        await fetchImports(mod, depth + 1);
      } catch(e){}
    }
  }
  // ?assets=<list> names a text file beside the page with one relative
  // path per line (pictures, sounds, data). Each file is fetched as bytes
  // and put at the same path under the FS root, so GFX.LOADIMAGE and
  // friends find it there as on the desktop.
  async function toRgba(bytes, tw, th){
    const pic = await createImageBitmap(new Blob([bytes]));
    const s = Math.max(tw / pic.width, th / pic.height);
    const sw = tw / s, sh = th / s;
    const c = document.createElement('canvas'); c.width = tw; c.height = th;
    const g = c.getContext('2d'); g.imageSmoothingQuality = 'high';
    g.drawImage(pic, (pic.width - sw) / 2, (pic.height - sh) / 2, sw, sh, 0, 0, tw, th);
    const px = g.getImageData(0, 0, tw, th).data;
    const out = new Uint8Array(8 + px.length);
    const head = new DataView(out.buffer);
    head.setUint32(0, tw, true); head.setUint32(4, th, true);
    out.set(px, 8);
    return out;
  }
  async function fetchAssets(list){
    // Relative names only: //host/x would be another site.
    const allowed = p=> /^[\w.-][\w.\/-]*$/.test(p) && !p.includes('..');
    if (!list || !allowed(list)) return;
    let names = [];
    try { const r = await fetch(list, {cache:'no-store'}); if (r.ok) names = (await r.text()).split(/\r?\n/); } catch(e){}
    let n = 0;
    for (const raw of names) {
      // "path [WxH]": a picture with a size is also decoded here, cropped to
      // that shape and written beside it as <path>.rgba (width and height as
      // two little-endian 32-bit numbers, then RGBA), since the runtime
      // reads no PNG or JPEG itself.
      const fields = raw.trim().split(/\s+/);
      const name = fields[0];
      const size = fields[1] ? /^(\d{1,4})x(\d{1,4})$/.exec(fields[1]) : null;
      if (!allowed(name)) continue;
      try {
        const r = await fetch(name, {cache:'no-cache'});
        if (!r.ok) continue;
        const bytes = new Uint8Array(await r.arrayBuffer());
        let dir = '';
        for (const part of name.split('/').slice(0, -1)) {
          dir += '/' + part;
          try { Mod.FS.mkdir(dir); } catch(e){}
        }
        Mod.FS.writeFile('/' + name, bytes);
        if (size && /\.(png|jpe?g|webp)$/i.test(name)) Mod.FS.writeFile('/' + name + '.rgba', await toRgba(bytes, +size[1], +size[2]));
        n++;
      } catch(e){}
    }
    if (n) term.write('\r\n\x1b[2massets '+n+'\x1b[0m');
  }
  async function autoStart(){
    for (const step of beforeStart) { if (await step() === false) return; }
    const qp = new URLSearchParams(location.search);
    // Expose all query params to the program as /url_params.json in MEMFS
    // (e.g. ?name=... personalizes a shared game link).
    try {
      const params = Object.fromEntries(qp.entries());
      // A page of the same site can hand over what must not stand in the
      // address (a PIN) as JSON under sessionStorage 'jdb_params'.
      try { Object.assign(params, JSON.parse(sessionStorage.getItem('jdb_params') || '{}')); } catch(e){}
      params.__origin = location.origin;   // lets a program talk back to its own host
      params.__lang = (navigator.language || 'de');
      Mod.FS.writeFile('/url_params.json', JSON.stringify(params));
    } catch(e){}
    let prog = qp.get('prog'); if(!prog) return;
    const mode = (qp.get('mode')||'run').toLowerCase();
    let src = null;
    if (/^https?:\/\//i.test(prog)) {
      try { const r = await fetch(prog, {cache:'no-store'}); if (r.ok) src = await r.text(); } catch(e){}
    } else {
      if (!/\.\w+$/.test(prog)) prog += '.jdb';
      src = readMaybe('/'+prog);
      if (src !== null) progDir = dirOf('/'+prog);
      if (src === null) {
        try { const r = await fetch(prog, {cache:'no-store'}); if (r.ok) src = await r.text(); } catch(e){}
      }
    }
    if (src === null) { term.write('\r\n\x1b[31mcannot load '+prog+'\x1b[0m'); prompt(); return; }
    src = normalizeInput(src);
    await fetchImports(src, 0);
    await fetchAssets(qp.get('assets'));
    program = src; if(editor) editor.setValue(program);
    term.write('\r\n\x1b[32mloaded '+prog+' ('+src.split('\n').length+' lines)\x1b[0m');
    if (mode === 'run') {
      // The page lays out what the program needs before it draws.
      emit("before-run", {code: program});
      await new Promise(r=> setTimeout(r, 80));
      term.write('\r\n\x1b[90m--- run ---\x1b[0m\r\n'); await runCode(program);
    }
    prompt();
  }
  function maybeAutoStart(){ if(ready && Mod && !autoDone){ autoDone=true; autoStart(); } }

  // A program from a link asks the visitor before it changes the clipboard.
  // While a message stands on the page a further request is dropped, so the
  // text cannot change under the visitor's finger.
  function askClipboard(text){
    const open = document.getElementById('store-note');
    if (open && !open.hidden) return;
    const shown = text.replace(/[^\x20-\x7e\u00a1-\u02ff\u0370-\u052f]+/g, ' ').slice(0, 80);
    store.note('This program wants to put ' + text.length + ' characters on your clipboard: "' + shown + (text.length > 80 ? ' ...' : '') + '"',
      {label:'Allow', run:()=> copyText(text)});
  }

  // ---- text input for graphics programs ----
  // A program writes /input_request.json ({"prompt","max","value"}); the
  // page shows a real text field and answers in /input_reply.json with
  // {"ok":true,"text":...} or {"ok":false}, then removes the request.
  {
    const box = document.getElementById('askbox');
    const field = document.getElementById('askinput');
    const count = document.getElementById('askcount');
    let asking = false;
    const showCount = ()=>{ count.textContent = field.maxLength > 0 ? field.value.length + ' / ' + field.maxLength : ''; };
    function answer(reply){
      try { Mod.FS.writeFile('/input_reply.json', JSON.stringify(reply)); } catch(e){}
      try { Mod.FS.unlink('/input_request.json'); } catch(e){}
      box.classList.remove('open'); field.blur(); asking = false;
      document.getElementById('canvas').focus();
    }
    box.addEventListener('submit', (e)=>{ e.preventDefault(); answer({ok:true, text:field.value}); });
    document.getElementById('askcancel').addEventListener('click', ()=> answer({ok:false}));
    for (const t of ['keydown','keyup','keypress'])
      box.addEventListener(t, (e)=>{ e.stopPropagation(); if (t === 'keydown' && e.key === 'Escape') answer({ok:false}); });
    field.addEventListener('input', showCount);
    setInterval(()=>{
      if (!Mod) return;
      // A program puts text on the clipboard by writing /clipboard_set.txt.
      const clip = readMaybe('/clipboard_set.txt');
      if (clip !== null) {
        try { Mod.FS.unlink('/clipboard_set.txt'); } catch(e){}
        if (inGuestMode()) askClipboard(clip); else copyText(clip);
      }
      if (asking) return;
      const raw = readMaybe('/input_request.json');
      if (raw === null) return;
      let req = {};
      try { req = JSON.parse(raw); } catch(e){}
      asking = true;
      document.getElementById('asklabel').textContent = req.prompt || '';
      field.maxLength = req.max > 0 ? req.max : 524288;
      field.value = req.value || '';
      showCount();
      box.classList.add('open');
      field.focus();
    }, 150);
  }

  // ---- share sheet for graphics programs ----
  // A program writes /share_request.json ({"head","title","text","url",
  // "send","copy","close","copied"}); the page shows a sheet whose send
  // button opens the system share dialog (hidden where there is none) and
  // whose copy button copies the url. Closing it answers in
  // /share_reply.json with {"how":"share"|"copy"|"close"} and removes the
  // request.
  {
    const box = document.getElementById('sharebox');
    const send = document.getElementById('sharesend');
    const copy = document.getElementById('sharecopy');
    const note = document.getElementById('sharenote');
    let req = null, how = 'close';
    function done(){
      try { Mod.FS.writeFile('/share_reply.json', JSON.stringify({how})); } catch(e){}
      try { Mod.FS.unlink('/share_request.json'); } catch(e){}
      box.classList.remove('open'); req = null;
      document.getElementById('canvas').focus();
    }
    send.addEventListener('click', ()=>{
      if (!req || !navigator.share) return;
      navigator.share({title: req.title || '', text: req.text || '', url: req.url || ''})
        .then(()=>{ how = 'share'; done(); })
        .catch(()=>{});
    });
    copy.addEventListener('click', ()=>{
      if (!req) return;
      copyText(req.url || '');
      how = 'copy';
      note.textContent = req.copied || '';
    });
    document.getElementById('shareclose').addEventListener('click', done);
    setInterval(()=>{
      if (!Mod || req) return;
      const raw = readMaybe('/share_request.json');
      if (raw === null) return;
      try { req = JSON.parse(raw); } catch(e){ req = {}; }
      how = 'close';
      document.getElementById('sharehead').textContent = req.head || '';
      send.textContent = req.send || 'Share';
      send.style.display = navigator.share ? '' : 'none';
      copy.textContent = req.copy || 'Copy link';
      document.getElementById('shareclose').textContent = req.close || 'Close';
      note.textContent = '';
      box.classList.add('open');
    }, 150);
  }

  // ---- wasm runtime ----
  // jdbasic.wasm carries the version index.html gives jdbasic.js, so a browser
  // never pairs one build's script with another build's code.
  const buildTag = ((document.querySelector('script[src^="jdbasic.js"]') || {}).src || '').split('?')[1] || '';
  // tools/web_pack.jdb names the runtime packed with gzip in a meta tag. It is
  // unpacked here, so it needs nothing from the web server. Without the tag, or
  // when anything goes wrong, the runtime loads jdbasic.wasm by itself.
  async function packedWasm(){
    const tag = document.querySelector('meta[name="jdb-wasm"]');
    if (!tag || typeof DecompressionStream === 'undefined') return undefined;
    try {
      const r = await fetch(tag.content);
      if (!r.ok) return undefined;
      const size = +tag.dataset.size || 0, reader = r.body.getReader(), parts = [];
      let n = 0, shown = -1;
      for (;;){
        const { done, value } = await reader.read();
        if (done) break;
        parts.push(value); n += value.length;
        const pct = size ? Math.min(100, Math.floor(n * 100 / size)) : 0;
        if (pct >= shown + 5){ shown = pct; setStatus('loading ' + pct + '%');
          term.write('\r\x1b[2mloading jdBasic ' + pct + '%\x1b[0m\x1b[K'); }
      }
      term.write('\r\x1b[K');
      const blob = new Blob(parts), head = new Uint8Array(await blob.slice(0, 2).arrayBuffer());
      // A server that names the packing in its header has the browser unpack it.
      if (head[0] !== 0x1f || head[1] !== 0x8b) return await blob.arrayBuffer();
      return await new Response(blob.stream().pipeThrough(new DecompressionStream('gzip'))).arrayBuffer();
    } catch(e){ return undefined; }
  }
  packedWasm().then(wasmBinary => createJdBasic({
    wasmBinary,
    locateFile: (file) => file + (buildTag ? '?' + buildTag : ''),
    canvas: document.getElementById('canvas'),
    jdbTermWrite: writeBytes,
    jdbOnError: (message, line, file)=> runError(message, line, file),
    // INPUT's line starts where the program's prompt ended; the write
    // callback runs once xterm has parsed everything written before it.
    jdbReadLine: ()=> new Promise(res=>{ flushText(); inputResolver=res; edReset();
      term.write('', ()=>{ if (ed.x0 < 0) ed.x0 = Math.min(term.buffer.active.cursorX, term.cols - 1); });
      if(!editorOpen) term.focus(); }),
    jdbGuest: inGuestMode,
    jdbPollKey: ()=> keyQueue.length ? keyQueue.shift() : -1,
    onScreenOpen: (w,h)=>{ showGfx(); },
    onScreenClose: ()=>{ hideGfx(); },
    onJdbReady: ()=>{ ready=true; setStatus('runtime ready','var(--green)');
      term.write('\r\n\x1b[2mDIR [folder] . CD folder . LOAD name . RUN . NEW . EDIT . SAVE name . LIST . CLS\x1b[0m');
      term.write('\r\n\x1b[2mlessons/ = the Train jdBasic samples . music/ = When Kaiku Dreams Techno (LOAD "music/trance_live")\x1b[0m');
      prompt(); focusTerm(); maybeAutoStart(); }
  })).then(M=>{ Mod=M; emit("ready", {}); maybeAutoStart(); }).catch(e=>{ setStatus('runtime failed','var(--red)'); term.write('\r\nload error: '+e); });

  const api = {
    on, emit, beforeStart, beforeRun,
    get fs(){ return Mod && Mod.FS; },
    get module(){ return Mod; },
    get term(){ return term; },
    get editor(){ return editor; },
    get running(){ return running; },
    get cwd(){ return cwd; }, set cwd(p){ cwd = p; },
    get program(){ return program; },
    setProgram(src, path){ program = src; if (path) progDir = dirOf(path);
      if (editor) editor.setValue(src); emit("program", {src, path}); },
    runCode, stop, check, textLines,
    openEditor,
    repl(line){ term.write(line + '\r\n'); processLine(line); },
    closeEditor(){ if (!editorOpen) return;
      document.getElementById('editor-overlay').classList.remove('open');
      editorOpen=false; term.focus(); term.write('\r\n\x1b[2m[editor closed]\x1b[0m'); prompt(); },
    async runFromEditor(){ if (running){ term.write("\r\na program is running"); return; }
      document.getElementById('editor-overlay').classList.remove('open'); editorOpen=false;
      term.focus(); term.write('\r\n\x1b[90m--- run ---\x1b[0m\r\n'); await runCode(program); prompt(); },
    async runProgram(){ if (running){ term.write("\r\na program is running"); return; }
      term.write('\r\n\x1b[90m--- run ---\x1b[0m\r\n'); await runCode(program); prompt(); },
    clearTerm(){ term.clear(); prompt(); },
    openFile(){ document.getElementById('fileopen').click(); },
    saveFile(){ const code = program;
      const blob = new Blob([code], {type:'text/plain'});
      const a=document.createElement('a'); a.href=URL.createObjectURL(blob);
      a.download='program.jdb'; a.click(); URL.revokeObjectURL(a.href); }
  };
  document.getElementById('fileopen').addEventListener('change', function(ev){
    const f=ev.target.files[0]; if(!f) return;
    const r=new FileReader();
    r.onload=()=>{ program=r.result; if(editor) editor.setValue(program); emit("program", {src:program, path:''}); };
    r.readAsText(f); ev.target.value='';
  });
  return api;
})();
