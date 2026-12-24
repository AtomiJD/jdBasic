// The examples: cards with a picture for the programs that come with the
// page. Only programs that are in this build show, and a program of the build
// that has no card yet is listed at the end.
const gallery = (function(){
  if (layout.fs) return null;
  // [path, title, what it is, group]; the picture is gallery/<name>.png.
  const CARDS = [
    ['/bunnies/bunnies.jdb', 'Three Bunnies', 'A role-playing game with a village, a mill and a king of dust. Its figures, maps and songs open in the editors. Arrows walk, Enter talks.', 'Games'],
    ['/space_shooter.jdb', 'Stellar Drift', 'A space shooter in vector style. Arrows fly, Space fires.', 'Games'],
    ['/tetris_game.jdb', 'Tetris', 'Falling blocks in the terminal. Arrows move and turn, Esc ends.', 'Games'],
    ['/snake_game.jdb', 'Snake', 'Eat and grow. W A S D steer, Q ends.', 'Games'],
    ['/minesweeper.jdb', 'Minesweeper', 'W A S D move, Space opens, F sets a flag, Q ends.', 'Games'],
    ['/orbs.jdb', 'Orbs', 'Colourful orbs drift over the screen. Any key ends.', 'Graphics'],
    ['/universe.jdb', 'Bubble universe', 'Thousands of points, computed with whole arrays.', 'Graphics'],
    ['/fern.jdb', 'Fern', 'The Barnsley fern grows point by point.', 'Graphics'],
    ['/turtle_tree.jdb', 'Tree', 'A turtle draws a tree with recursion. Esc ends.', 'Graphics'],
    ['/turtle_fib.jdb', 'Fibonacci spiral', 'Squares and a spiral, drawn by a turtle.', 'Graphics'],
    ['/graph_demo.jdb', 'Rainbow lines', 'Bouncing lines with colour gradients.', 'Graphics'],
    ['/graph_v2.jdb', 'Shapes', 'Circles, ellipses, sectors and round corners. A key goes on.', 'Graphics'],
    ['/fontdemo.jdb', 'Text and colour bars', 'A font over animated bars. Any key ends.', 'Graphics'],
    ['/gfxtest.jdb', 'Moving shapes', 'The smallest animation: 23 lines. Any key ends.', 'Graphics'],
    ['/imgui_demo.jdb', 'Windows and widgets', 'Menus, fields, sliders and tables with GUI.*.', 'Graphics'],
    ['/scene_wave.jdb', 'Wave', '576 columns under a glowing orb. Left and Right turn, Space starts a ripple.', '3D'],
    ['/wf_cube.jdb', 'Cube of letters', 'A turning cube in the terminal.', '3D'],
    ['/music/synthwave_highway.jdb', 'Neon Highway', 'Synthwave in E minor, with a show.', 'Music'],
    ['/music/disco_glitter.jdb', 'Glitter Ball', 'Nu-disco in A minor, with a show.', 'Music'],
    ['/music/house_rooftop.jdb', 'Rooftop Sunday', 'Deep house in D minor, with a show.', 'Music'],
    ['/music/acid_copper.jdb', 'Copper Wire', 'Acid techno in A phrygian, with a show.', 'Music'],
    ['/music/trance_live.jdb', 'Kaiku in A minor', 'Five minutes of trance, with a show.', 'Music'],
    ['/music/dnb_nightbus.jdb', 'Night Bus', 'Liquid drum and bass in F minor, with a show.', 'Music'],
    ['/tools/sprite.jdb', 'Sprite editor', 'Draw and animate figures: layers, palettes, ghosts, clips, GIF.', 'Tools'],
    ['/tools/tiles.jdb', 'Map editor', 'Paint maps with two large tile sets, or have one made, and walk through it.', 'Tools'],
    ['/tools/music.jdb', 'Music editor', 'Write songs: chords, grooves, own sounds, effects, WAV. With six songs to start from.', 'Tools'],
    ['/examples/walk.jdb', 'Walking figure', 'Shows a figure from the sprite editor. Arrows walk.', 'Tools'],
    ['/examples/map.jdb', 'Scrolling map', 'Shows a map from the map editor, with walls.', 'Tools'],
    ['/examples/song.jdb', 'Song', 'Plays a song of the music editor. Esc ends.', 'Tools'],
    ['/oneliners.jdb', 'One line of code', 'Pictures of text, each made by one line.', 'Text and data'],
    ['/sqlite_demo.jdb', 'Database', 'SQL in the browser: a table, rows and queries.', 'Text and data']
  ];
  const GROUPS = ['All', 'Games', 'Graphics', '3D', 'Music', 'Tools', 'Text and data', 'Lessons', 'More'];
  const FOLDERS = ['/', '/tools', '/examples'];
  const el = (tag, cls, text)=>{ const n = document.createElement(tag); if (cls) n.className = cls; if (text != null) n.textContent = text; return n; };
  const nameOf = p => p.slice(p.lastIndexOf('/') + 1).replace(/\.\w+$/, '');
  const read = p =>{ try { return ide.fs.readFile(p, { encoding:'utf8' }); } catch(e){ return null; } };
  const list = d =>{ try { return ide.fs.readdir(d).filter(f => /\.jdb$/i.test(f)).sort(); } catch(e){ return []; } };

  // The lessons say what they are in their first lines:
  //   ' Train jdBasic - lesson 02: 02 | If and For | Decisions and Loops
  //   ' Chapter: Inline IF
  function lessons(){
    const by = new Map();
    for (const f of list('/lessons')){
      const src = read('/lessons/' + f) || '';
      const head = src.match(/lesson (\d+):\s*\d+\s*\|\s*([^|\n]+?)\s*\|\s*([^\n]+)/), chapter = src.match(/^'\s*Chapter:\s*([^\n]+)/m);
      if (!head || !chapter) continue;
      if (!by.has(head[1])) by.set(head[1], { title:'Lesson ' + Number(head[1]) + ': ' + head[2], text:head[3].trim(), group:'Lessons', parts:[] });
      by.get(head[1]).parts.push({ path:'/lessons/' + f, title:chapter[1].trim() });
    }
    return [...by.keys()].sort().map(k => by.get(k));
  }
  function all(){
    const known = new Set(CARDS.map(c => c[0]));
    const out = CARDS.filter(c => read(c[0]) !== null || packs.has(c[0])).map(([path, title, text, group])=> ({ path, title, text, group, pic:'gallery/' + nameOf(path) + '.png' }));
    out.push(...lessons());
    for (const d of FOLDERS) for (const f of list(d)){
      const path = (d === '/' ? '' : d) + '/' + f;
      if (known.has(path)) continue;
      const line = (read(path).match(/^'\s*([A-Za-z][^\n]*)/m) || ['', ''])[1];
      out.push({ path, title:nameOf(f).replace(/_/g, ' '), text:line, group:'More' });
    }
    return out;
  }

  let dlg = null, find, chips, grid, note, items = [], group = 'All', loading = false;
  async function use(it, run){
    if (loading) return;
    if (packs.has(it.path)){
      loading = true;
      const ok = await packs.need(it.path, pct =>{ note.textContent = 'Loading ' + it.title + ', ' + pct + '%'; });
      loading = false;
      note.textContent = ok ? '' : packs.failed(it.path);
      if (!ok || !dlg.open) return;
    }
    if (run && ide.running){
      if (!ide.stop){ note.textContent = 'A program is running. End it first.'; return; }
      ide.stop();
      for (let i = 0; i < 40 && ide.running; i++) await new Promise(r => setTimeout(r, 50));
      if (ide.running){ note.textContent = 'The running program does not end. Try again in a moment.'; return; }
    }
    if (!await layout.replaceProgram(read(it.path), it.path, '"' + it.title + '"')) return;
    dlg.close();
    if (run) layout.run(); else { layout.show('code'); if (ide.editor) ide.editor.focus(); }
  }
  const act = (text, label, fn, cls)=>{ const b = el('button', cls, text); b.type = 'button'; b.setAttribute('aria-label', label); b.onclick = fn; return b; };
  function card(it){
    const c = el('article', 'card');
    if (it.pic){
      const p = act('', 'Run ' + it.title, ()=> use(it, true), 'pic'); p.tabIndex = -1;
      const img = el('img'); img.alt = ''; img.loading = 'lazy'; img.src = it.pic;
      img.onerror = ()=>{ img.remove(); p.classList.add('none'); p.textContent = it.title; };
      p.append(img); c.append(p);
    }
    c.append(el('h3', '', it.title), el('p', '', it.text));
    if (it.parts){
      const ul = el('div', 'parts');
      for (const part of it.parts) ul.append(act(part.title, 'Open ' + part.title, ()=> use(part, false)));
      c.append(ul);
    } else {
      const row = el('div', 'row');
      row.append(act('▶ Run', 'Run ' + it.title, ()=> use(it, true), 'run'), act('Open', 'Open ' + it.title + ' in the editor', ()=> use(it, false)));
      c.append(row);
    }
    return c;
  }
  function draw(){
    const words = find.value.toLowerCase().split(/\s+/).filter(Boolean);
    const hits = items.filter(it => (group === 'All' || it.group === group)
      && words.every(w => (it.title + ' ' + it.text + ' ' + it.group + ' ' + (it.path || '') + ' ' + (it.parts || []).map(p => p.title).join(' ')).toLowerCase().includes(w)));
    grid.replaceChildren(...hits.map(card));
    note.textContent = hits.length ? '' : 'No example matches.';
    for (const b of chips.children) b.setAttribute('aria-pressed', String(b.textContent === group));
  }
  function build(){
    dlg = el('dialog'); dlg.id = 'gallery'; dlg.setAttribute('aria-label', 'Examples');
    const head = el('div', 'head');
    find = el('input'); find.type = 'search'; find.placeholder = 'Filter'; find.setAttribute('aria-label', 'Filter the examples');
    find.oninput = draw;
    head.append(el('h2', '', 'Examples'), find, act('✕', 'Close the examples', ()=> dlg.close()));
    chips = el('div', 'chips');
    note = el('p', 'note'); note.setAttribute('role', 'status');
    grid = el('div', 'grid');
    dlg.append(head, chips, note, grid);
    dlg.addEventListener('click', e=>{ if (e.target === dlg) dlg.close(); });
    document.body.append(dlg);
  }
  function open(){
    if (!dlg) build();
    items = ide.fs ? all() : [];
    chips.replaceChildren(...GROUPS.filter(g => g === 'All' || items.some(i => i.group === g)).map(g => act(g, g, ()=>{ group = g; draw(); })));
    draw();
    if (!ide.fs) note.textContent = 'The runtime is still loading.';
    if (!dlg.open) dlg.showModal();
    if (layout.narrow.matches) dlg.focus(); else find.focus();
  }
  ide.on('ready', ()=>{ if (dlg && dlg.open) open(); });
  ide.on('gallery', open);
  return { open, CARDS };
})();
