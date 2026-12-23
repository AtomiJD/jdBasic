// Help while typing: completion and hover from the reference, and marks on
// the lines with an error.
(function(){
  if (layout.fs || !help) return;
  const WORD = /[A-Za-z_][\w.]*\$?/g;
  const bar = document.getElementById('error-bar');

  // The word that touches the column, with its range.
  function wordAt(model, pos){
    for (const m of model.getLineContent(pos.lineNumber).matchAll(WORD))
      if (m.index < pos.column && pos.column - 1 <= m.index + m[0].length) return { text:m[0], from:m.index + 1, to:m.index + 1 + m[0].length };
    return null;
  }
  // Whether the column lies in a string or a comment.
  function inText(line, column){
    let quoted = false;
    for (let i = 0; i < column - 1; i++){
      if (line[i] === '"') quoted = !quoted; else if (line[i] === "'" && !quoted) return true;
    }
    return quoted;
  }
  const kindOf = (model, line)=> ide.textLines(model.getValue()).get(line);
  const range = (pos, w)=> ({ startLineNumber:pos.lineNumber, endLineNumber:pos.lineNumber, startColumn:w.from, endColumn:w.to });

  function setUp(editor, monaco){
    const Kind = monaco.languages.CompletionItemKind;
    monaco.languages.setLanguageConfiguration('jdbasic', {
      wordPattern:/[A-Za-z_][\w.]*\$?|\d+(?:\.\d+)?/,
      comments:{ lineComment:"'" }, brackets:[['(', ')'], ['[', ']'], ['{', '}']],
      autoClosingPairs:[{ open:'(', close:')' }, { open:'[', close:']' }, { open:'{', close:'}' }, { open:'"', close:'"', notIn:['string', 'comment'] }]
    });
    monaco.languages.registerCompletionItemProvider('jdbasic', {
      triggerCharacters:['.'],
      async provideCompletionItems(model, pos){
        const kinds = ide.textLines(model.getValue());
        if (kinds.get(pos.lineNumber) === 'text' || inText(model.getLineContent(pos.lineNumber), pos.column)) return { suggestions:[] };
        let idx; try { idx = await help.load(); } catch(e){ return { suggestions:[] }; }
        const w = wordAt(model, pos);
        const typed = w && w.from < pos.column ? { from:w.from, to:pos.column } : { from:pos.column, to:pos.column };
        const at = range(pos, typed), list = [], taken = new Set();
        for (const n in idx.names){
          const e = idx.names[n], off = help.nameOff(n); taken.add(n);
          list.push({ label:n, kind:Kind.Function, insertText:n, range:at, detail:e.sig,
            documentation:(off ? 'Not in the browser: ' + off + '\n\n' : '') + e.text, sortText:(off ? '3' : '1') + n });
        }
        for (const k of [...idx.keywords, 'ENDTEXT']) if (!taken.has(k)){ taken.add(k); list.push({ label:k, kind:Kind.Keyword, insertText:k, range:at, sortText:'1' + k }); }
        // Names of the program itself, except the word being typed.
        const own = new Map(), here = w ? w.text.toUpperCase() : '';
        const code = model.getLinesContent().filter((_, i)=> kinds.get(i + 1) !== 'text').join('\n');
        for (const m of code.replace(/"[^"\n]*"|'.*/g, ' ').matchAll(WORD)) if (!own.has(m[0].toUpperCase())) own.set(m[0].toUpperCase(), m[0]);
        for (const [u, t] of own) if (u !== here && !taken.has(u)) list.push({ label:t, kind:Kind.Variable, insertText:t, range:at, sortText:'0' + t });
        return { suggestions:list };
      }
    });
    monaco.languages.registerHoverProvider('jdbasic', {
      async provideHover(model, pos){
        const w = wordAt(model, pos);
        if (!w || inText(model.getLineContent(pos.lineNumber), w.from)) return null;
        const kind = kindOf(model, pos.lineNumber);
        if (kind === 'text' || (kind === 'head' && /^text$/i.test(w.text))) return null;
        try { await help.load(); } catch(e){ return null; }
        const n = help.nameFor(w.text); if (!n) return null;
        const e = help.index.names[n], off = help.nameOff(n);
        const plain = t => t.replace(/[\\`*_{}[\]()#+\-.!<>|]/g, '\\$&');
        const contents = [{ value:'```jdbasic\n' + e.sig + '\n```' }, { value:plain(e.text) }];
        if (off) contents.push({ value:'**Not in the browser.** ' + plain(off) });
        contents.push({ value:'F1 opens the help' });
        return { range:range(pos, w), contents };
      }
    });

    // ---- errors ----
    const model = ()=> editor.getModel();
    const marks = editor.createDecorationsCollection();
    const markers = (owner, list)=> monaco.editor.setModelMarkers(model(), owner, list.map(({ message, line })=>{
      const n = Math.max(1, Math.min(model().getLineCount(), line));
      return { severity:monaco.MarkerSeverity.Error, message, startLineNumber:n, endLineNumber:n,
        startColumn:model().getLineFirstNonWhitespaceColumn(n) || 1, endColumn:model().getLineMaxColumn(n) }; }));
    function clear(){ marks.clear(); markers('run', []); bar.hidden = true; }
    let ran = '';
    ide.on('run-start', ({ code })=>{ ran = code; clear(); });
    ide.on('run-error', ({ message, line, file })=>{
      // A line typed at the prompt has no place in the editor.
      const src = ide.program;
      if (ran && ran.trim() !== src.trim() && ran.length !== src.length) return;
      const here = !file && line >= 1 && line <= model().getLineCount();
      if (here){
        markers('run', [{ message, line }]);
        marks.set([{ range:new monaco.Range(line, 1, line, 1), options:{ isWholeLine:true, className:'err-line', linesDecorationsClassName:'err-gutter' } }]);
      }
      bar.textContent = '';
      const text = document.createElement('span');
      text.textContent = (here ? 'Line ' + line + ': ' : file ? file + (line ? ', line ' + line : '') + ': ' : '') + message;
      text.title = message; bar.append(text);
      if (here){
        const go = document.createElement('button'); go.textContent = 'Go to line ' + line;
        go.onclick = ()=>{ layout.show('code'); editor.setPosition({ lineNumber:line, column:model().getLineFirstNonWhitespaceColumn(line) || 1 });
          editor.revealLineInCenter(line); editor.focus(); };
        bar.append(go);
      }
      const no = document.createElement('button'); no.textContent = '✕'; no.setAttribute('aria-label', 'Close the message'); no.onclick = ()=>{ bar.hidden = true; };
      bar.append(no);
      // On a phone the output shows, so the message stands there.
      if (layout.narrow.matches) document.querySelector('.term-bar').before(bar); else document.getElementById('editor').before(bar);
      bar.hidden = false;
    });

    // The check runs after a pause in typing, while no program runs.
    let timer = 0;
    async function check(){
      if (!ide.check || ide.running) return;
      const version = model().getVersionId();
      let found = [];
      try { found = await ide.check(model().getValue()) || []; } catch(e){ return; }
      if (version === model().getVersionId()) markers('check', found);
    }
    const soon = ()=>{ clearTimeout(timer); timer = setTimeout(check, 700); };
    editor.onDidChangeModelContent(()=>{ clear(); soon(); });
    ide.on('run-end', soon); ide.on('ready', soon); soon();
    editor.onDidFocusEditorText(()=>{ help.load().catch(()=>{}); });
  }
  if (ide.editor) setUp(ide.editor, window.monaco); else ide.on('editor-ready', e=> setUp(e.editor, e.monaco));
})();
