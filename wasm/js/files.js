// The Files panel: the visitor's projects and files as a tree, and what can
// be done with them.
const files = (function(){
  const { el, modal, sizeText } = store;
  const TEXT = /\.(jdb|bas|txt|md|csv|json|ini|xml|html|css|js|svg|log)$/i;
  const rel = p => p.slice(store.root.length + 1);
  const count = (n, word)=> n + ' ' + word + (n === 1 ? '' : 's');

  // ---- questions in the page ----
  // Shows a question with buttons [{label, value, main, danger}]; resolves
  // with the value of the one pressed, null after Esc.
  function ask(title, text, choices){
    return new Promise(answer =>{
      let result = null;
      const dlg = modal('jd-ask', title);
      dlg.append(el('h2', { text:title }), el('p', { text }), el('div', { class:'jd-row' },
        ...choices.map(c => el('button', { type:'button', class:c.danger ? 'danger' : c.main ? 'run' : '', text:c.label,
          onclick:()=>{ result = c.value; dlg.close(); } }))));
      dlg.addEventListener('close', ()=>{ dlg.remove(); answer(result); });
      document.body.appendChild(dlg); dlg.showModal();
    });
  }
  // Asks for a name; check answers what is wrong with it, or ''.
  function askName(title, label, value, check, button){
    return new Promise(answer =>{
      let result = null;
      const dlg = modal('jd-ask', title);
      const input = el('input', { type:'text', value, maxlength:'100', autocomplete:'off', spellcheck:'false' });
      const wrong = el('p', { class:'jd-status jd-warn', role:'status' });
      const form = el('form', { method:'dialog' }, el('h2', { text:title }),
        el('label', { class:'jd-field' }, el('span', { text:label }), input), wrong,
        el('div', { class:'jd-row' }, el('button', { type:'submit', class:'run', text:button }),
          el('button', { type:'button', text:'Cancel', onclick:()=> dlg.close() })));
      form.addEventListener('submit', e =>{
        e.preventDefault();
        const name = input.value.trim(), bad = check(name);
        if (bad){ wrong.textContent = bad; input.focus(); return; }
        result = name; dlg.close();
      });
      dlg.append(form);
      dlg.addEventListener('close', ()=>{ dlg.remove(); answer(result); });
      document.body.appendChild(dlg); dlg.showModal();
      input.focus();
      const dot = value.lastIndexOf('.'); input.setSelectionRange(0, dot > 0 ? dot : value.length);
    });
  }
  const withExt = name => /\.\w+$/.test(name) ? name : name + '.jdb';
  // Names that differ only in capitals are one file on Windows and macOS.
  function taken(dir, name, except){
    for (const s of store.walk(dir))
      if (store.parent(s.path) === dir && s.path !== except && store.base(s.path).toLowerCase() === name.toLowerCase()) return true;
    return false;
  }
  const nameCheck = (dir, make, except)=> name =>{
    const bad = store.nameError(name); if (bad) return bad;
    return taken(dir, make(name), except) ? 'There is already something with this name.' : '';
  };
  // Runs a change of the file system and shows what went wrong with it.
  async function attempt(what, change){
    try { await change(); return true; }
    catch(e){ store.note(what + ' did not work: ' + (e && e.message || e)); return false; }
  }

  // ---- the panel ----
  const panel = el('section', { class:'files-panel', 'aria-label':'Files' });
  const tree = el('div', { class:'files-tree', role:'tree', 'aria-label':'Your files' });
  const picker = el('input', { type:'file', multiple:true, hidden:true, 'aria-label':'Files to add' });
  picker.addEventListener('change', ()=>{ addFiles([...picker.files].map(f => ({ name:f.name, file:f }))); picker.value = ''; });
  const tools = {};
  function tool(id, label, title, run){
    tools[id] = el('button', { type:'button', text:label, title, onclick:run });
    return tools[id];
  }
  const empty = el('p', { class:'files-empty', text:'No files yet. SAVE "name" at the prompt, New file, or drop files here.' });
  panel.append(
    el('div', { class:'files-bar', role:'toolbar', 'aria-label':'File commands' },
      tool('newFile', 'New file', 'Make a program in the selected project', newFile),
      tool('newProject', 'New project', 'Make a folder with a program in it', newProject),
      tool('save', 'Save', 'Write the open program into its file (Ctrl+S)', ()=> save()),
      tool('add', 'Add files', 'Copy files from this computer; dropping them on the page does the same', ()=> picker.click()),
      tool('open', 'Open', 'Open the selected file (Enter)', ()=> openItem(selected)),
      tool('rename', 'Rename', 'Rename the selected file or project (F2)', ()=> rename(selected)),
      tool('download', 'Download', 'Save the selected file on this computer', ()=> download(selected)),
      tool('remove', 'Delete', 'Delete the selected file or project (Del)', ()=> remove(selected))),
    tree, empty, picker);
  document.getElementById('files-slot').appendChild(panel);

  // Brings the panel into view when the page has it folded away.
  function show(){
    if (typeof layout !== 'undefined') layout.show('files');
  }

  let selected = '';            // path of the selected file or folder
  const open = new Set();       // folders shown with what they hold
  function render(){
    if (!ide.fs) return;
    const all = store.walk(store.root);
    if (selected && !all.some(s => s.path === selected)) selected = '';
    const hadFocus = tree.contains(document.activeElement);
    tree.textContent = '';
    fill(tree, store.root, all, 1);
    empty.hidden = all.length > 0;
    const s = selected && store.stat(selected);
    tools.open.disabled = tools.download.disabled = !s || s.dir;
    tools.rename.disabled = tools.remove.disabled = !s;
    const first = item(selected) || tree.querySelector('[role=treeitem]');
    if (first){ first.tabIndex = 0; if (hadFocus) first.focus(); }
  }
  const item = path => [...tree.querySelectorAll('[role=treeitem]')].find(b => b.dataset.path === path);
  function fill(box, dir, all, level){
    const kids = all.filter(s => store.parent(s.path) === dir)
      .sort((a, b)=> b.dir - a.dir || store.base(a.path).localeCompare(store.base(b.path), 'en', { numeric:true }));
    for (const s of kids){
      const name = store.base(s.path), isOpen = open.has(s.path);
      const b = el('button', { type:'button', role:'treeitem', class:'files-item' + (s.dir ? ' folder' : ''), tabindex:'-1',
        'aria-level':String(level), 'aria-selected':String(s.path === selected) },
        el('span', { class:'files-mark', 'aria-hidden':'true', text:s.dir ? (isOpen ? '\u25BE' : '\u25B8') : '' }),
        el('span', { class:'files-name', text:name }));
      if (!s.dir) b.append(el('span', { class:'files-size', text:sizeText(s.size) }));
      b.style.setProperty('--level', level);
      b.dataset.path = s.path;
      if (s.dir) b.setAttribute('aria-expanded', String(isOpen));
      if (s.path === store.path){
        b.setAttribute('aria-current', 'true');
        if (store.edited) b.append(el('span', { class:'files-changed', title:'Has changes that are not saved', 'aria-label':'not saved', text:'\u25CF' }));
      }
      b.addEventListener('click', ()=>{
        const again = selected === s.path;
        if (s.dir) isOpen ? open.delete(s.path) : open.add(s.path);
        select(s.path);
        if (!s.dir && again) openItem(s.path);
      });
      box.append(b);
      if (s.dir && isOpen){
        const group = el('div', { role:'group' });
        fill(group, s.path, all, level + 1); box.append(group);
      }
    }
  }
  function select(path){ selected = path; render(); const b = item(path); if (b) b.focus(); }

  tree.addEventListener('keydown', e =>{
    const at = document.activeElement.closest('[role=treeitem]'); if (!at || e.ctrlKey || e.metaKey || e.altKey) return;
    const list = [...tree.querySelectorAll('[role=treeitem]')], i = list.indexOf(at), path = at.dataset.path;
    const folder = at.hasAttribute('aria-expanded'), isOpen = open.has(path);
    const go = b =>{ if (b) select(b.dataset.path); };
    switch (e.key){
      case 'ArrowDown': go(list[i + 1]); break;
      case 'ArrowUp': go(list[i - 1]); break;
      case 'Home': go(list[0]); break;
      case 'End': go(list[list.length - 1]); break;
      case 'ArrowRight': if (folder && !isOpen){ open.add(path); select(path); } else if (folder) go(list[i + 1]); break;
      case 'ArrowLeft': if (folder && isOpen){ open.delete(path); select(path); } else go(item(store.parent(path))); break;
      case 'Enter': case ' ':
        if (folder){ isOpen ? open.delete(path) : open.add(path); select(path); } else { selected = path; openItem(path); } break;
      case 'F2': selected = path; rename(path); break;
      case 'Delete': selected = path; remove(path); break;
      default: return;
    }
    e.preventDefault(); e.stopPropagation();
  });

  // ---- commands ----
  // The folder new files go to: the selected one, or the one around it.
  function targetFolder(){
    const s = selected && store.stat(selected);
    return !s ? store.root : s.dir ? s.path : store.parent(s.path);
  }
  function reveal(path){
    for (let p = store.parent(path); p.length > store.root.length; p = store.parent(p)) open.add(p);
    selected = path; render();
  }
  // Before another program takes the place of an unsaved one. Answers false
  // when the visitor wants to stay.
  async function mayReplace(){
    if (!store.edited || !ide.program.trim()) return true;
    const name = store.path ? '"' + store.base(store.path) + '"' : 'The open program';
    const a = await ask('Unsaved changes', name + ' has changes that are in no file yet.', [
      { label:'Save', value:'save', main:true }, { label:'Discard', value:'discard' }, { label:'Cancel', value:null }]);
    return a === 'save' ? save() : a === 'discard';
  }
  async function openItem(path){
    const s = path && store.stat(path);
    if (!s || s.dir) return;
    if (path === store.path && store.edited){ ide.openEditor(); return; }
    const bytes = store.read(path);
    let text = null;
    try { text = new TextDecoder('utf-8', { fatal:!TEXT.test(path) }).decode(bytes); } catch(e){}
    if (text === null || (!TEXT.test(path) && text.includes('\0'))){
      store.note('"' + store.base(path) + '" is not a text. A program can read it; Download saves it on this computer.'); return;
    }
    if (!await mayReplace()) return;
    ide.setProgram(text, path);
    reveal(path); ide.openEditor();
  }
  // Writes the open program. A program without a file of the visitor (a new
  // one, or an example of the build) gets a name first.
  async function save(){
    if (!ide.fs) return false;
    let path = store.path;
    if (!path.startsWith(store.root + '/')){
      const dir = targetFolder();
      const name = await askName('Save the program', 'Name' + (dir === store.root ? '' : ' in ' + rel(dir)),
        store.freeName(dir, path ? store.base(path) : 'program.jdb'), nameCheck(dir, withExt), 'Save');
      if (name === null) return false;
      path = dir + '/' + withExt(name);
    }
    return attempt('Saving', async ()=>{ await store.save(path); reveal(path); });
  }
  async function newFile(){
    const dir = targetFolder();
    const name = await askName('New file', 'Name' + (dir === store.root ? '' : ' in ' + rel(dir)),
      store.freeName(dir, 'program.jdb'), nameCheck(dir, withExt), 'Make it');
    if (name === null || !await mayReplace()) return;
    const path = dir + '/' + withExt(name);
    await attempt('Making the file', ()=>{ store.write(path, ''); ide.setProgram('', path); reveal(path); ide.openEditor(); });
  }
  async function newProject(){
    const name = await askName('New project', 'Name', store.freeName(store.root, 'project'), nameCheck(store.root, n => n), 'Make it');
    if (name === null || !await mayReplace()) return;
    const path = store.root + '/' + name + '/main.jdb', src = 'PRINT "Hello from ' + name + '"\n';
    await attempt('Making the project', ()=>{ store.write(path, src); ide.setProgram(src, path); reveal(path); ide.openEditor(); });
  }
  async function rename(path){
    if (!path || !store.exists(path)) return;
    const dir = store.parent(path), old = store.base(path);
    const name = await askName('Rename "' + old + '"', 'New name', old, nameCheck(dir, n => n, path), 'Rename');
    if (name === null || name === old) return;
    await attempt('Renaming', ()=>{
      const to = dir + '/' + name;
      store.move(path, to);
      for (const p of [...open]) if (p === path || p.startsWith(path + '/')){ open.delete(p); open.add(to + p.slice(path.length)); }
      select(to);
    });
  }
  async function remove(path){
    const s = path && store.stat(path); if (!s) return;
    const n = s.dir ? store.walk(path).filter(f => !f.dir).length : 0;
    const what = s.dir ? 'the folder "' + rel(path) + '" with ' + count(n, 'file') : '"' + rel(path) + '"';
    if (await ask('Delete?', 'Delete ' + what + '? It cannot be brought back.',
      [{ label:'Cancel', value:null }, { label:'Delete', value:true, danger:true }]) !== true) return;
    await attempt('Deleting', ()=>{ store.remove(path); selected = ''; render(); });
  }
  function download(path){
    const s = path && store.stat(path); if (!s || s.dir) return;
    const a = el('a', { download:store.base(path) });
    a.href = URL.createObjectURL(new Blob([store.read(path)], { type:'application/octet-stream' }));
    a.click(); setTimeout(()=> URL.revokeObjectURL(a.href), 10000);
  }

  // ---- files from the computer ----
  // items: [{name: path relative to the target, file: File}]
  async function addFiles(items, dir = targetFolder()){
    if (!ide.fs || !items.length) return;
    const bad = items.filter(i => store.pathError(i.name));
    items = items.filter(i => !store.pathError(i.name));
    const there = items.filter(i => store.exists(dir + '/' + i.name));
    let both = false;
    if (there.length){
      const a = await ask('Replace?', count(there.length, 'file') + (there.length === 1 ? ' is' : ' are') + ' there already: ' +
        there.slice(0, 5).map(i => i.name).join(', ') + (there.length > 5 ? ', ...' : ''),
        [{ label:'Keep both', value:'both' }, { label:'Replace', value:'replace', danger:true }, { label:'Cancel', value:null }]);
      if (a === null) return;
      both = a === 'both';
    }
    await attempt('Adding the files', async ()=>{
      let last = '';
      for (const i of items){
        const bytes = new Uint8Array(await i.file.arrayBuffer());
        let path = dir + '/' + i.name;
        if (both) path = store.parent(path) + '/' + store.freeName(store.parent(path), store.base(path));
        store.write(path, bytes);
        // The open program follows its file unless it was changed since.
        if (path === store.path && !store.edited) ide.setProgram(store.readText(path), path);
        last = path;
      }
      if (last){ show(); reveal(last); }
    });
    if (bad.length) store.note(count(bad.length, 'file') + ' left out because of the name: ' + bad.slice(0, 3).map(i => i.name).join(', '));
  }
  // A dropped folder is read with everything in it.
  async function entriesOf(entry, prefix, out){
    if (entry.isFile) out.push({ name:prefix + entry.name, file:await new Promise((ok, no)=> entry.file(ok, no)) });
    else {
      const reader = entry.createReader();
      for (;;){
        const part = await new Promise((ok, no)=> reader.readEntries(ok, no));
        if (!part.length) break;
        for (const e of part) await entriesOf(e, prefix + entry.name + '/', out);
      }
    }
    return out;
  }
  const hasFiles = e => !!e.dataTransfer && [...e.dataTransfer.types].includes('Files');
  document.addEventListener('dragover', e =>{
    if (!hasFiles(e)) return;
    e.preventDefault(); e.stopPropagation(); e.dataTransfer.dropEffect = 'copy'; document.body.classList.add('dropping');
  }, true);
  document.addEventListener('dragleave', e =>{ if (!e.relatedTarget) document.body.classList.remove('dropping'); }, true);
  document.addEventListener('drop', async e =>{
    if (!hasFiles(e)) return;
    e.preventDefault(); e.stopPropagation(); document.body.classList.remove('dropping');
    const over = e.target.closest && e.target.closest('.files-item');
    let dir;
    if (over){ const s = store.stat(over.dataset.path); dir = s.dir ? s.path : store.parent(s.path); }
    // The list of dropped things is only valid during the event.
    const plain = [...e.dataTransfer.files].map(f => ({ name:f.name, file:f }));
    const entries = [...e.dataTransfer.items].map(i => i.webkitGetAsEntry && i.webkitGetAsEntry()).filter(Boolean);
    let items = plain;
    if (entries.some(x => x.isDirectory)){
      items = [];
      try { for (const x of entries) await entriesOf(x, '', items); }
      catch(err){ store.note('The dropped folder could not be read.'); return; }
    }
    addFiles(items, dir);
  }, true);

  document.addEventListener('keydown', e =>{
    if ((e.ctrlKey || e.metaKey) && !e.altKey && !e.shiftKey && e.key.toLowerCase() === 's' && !document.querySelector('dialog[open]')
        && !document.getElementById('gfx-overlay').classList.contains('open')){
      e.preventDefault(); e.stopPropagation(); save();
    }
  }, true);

  // Several files change at once after a program run; one redraw is enough.
  let due = 0;
  const redraw = ()=>{ if (!due) due = setTimeout(()=>{ due = 0; render(); }, 50); };
  ide.on('files', redraw); ide.on('document', redraw); ide.on('program', redraw);
  store.ready.then(redraw);

  return { save, newFile, newProject, open:openItem, rename, remove, download, add:addFiles, show, ask, askName };
})();
