// Packs: folders of the runtime's file system that are not part of the build.
// tools/web_pack.jdb puts each into one file, packs/<name>.pack, and it is
// loaded when a program needs it: gzip over a line of JSON, [[name, size], ...],
// and the bytes of the files one after the other. A folder may come in several
// packs: its own, which a program waits for, and those its packs.json names,
// {pack: [file, ...]}. They follow in the background into the same folder, and
// each leaves a file .complete_<pack> there when it has arrived.
const packs = (function(){
  const PACKS = {
    bunnies: { title:'Three Bunnies', wantedBy:['/tools'] }   // folders whose programs can use it too
  };
  const coming = {};   // name -> promise while it loads and once it is there
  const nameOf = path =>{ const n = String(path).split('/')[1]; return Object.hasOwn(PACKS, n) ? n : null; };
  const there = n =>{ try { ide.fs.stat('/' + n + '/.complete'); return true; } catch(e){ return false; } };

  async function fetchPack(n, tell, into){
    const tag = document.querySelector('meta[name="jdb-pack"][data-name="' + n + '"]');
    const r = await fetch(tag ? tag.content : 'packs/' + n + '.pack');
    if (!r.ok) throw new Error('the server answers ' + r.status);
    const size = +(tag && tag.dataset.size) || +r.headers.get('content-length') || 0;
    const reader = r.body.getReader(), parts = [];
    let got = 0;
    for (;;){
      const { done, value } = await reader.read();
      if (done) break;
      parts.push(value); got += value.length;
      if (size) tell(Math.min(100, Math.floor(got * 100 / size)));
    }
    const blob = new Blob(parts), head = new Uint8Array(await blob.slice(0, 2).arrayBuffer());
    // A server that names the packing in its header has the browser unpack it.
    const plain = head[0] === 0x1f && head[1] === 0x8b ? new Response(blob.stream().pipeThrough(new DecompressionStream('gzip'))) : new Response(blob);
    const bytes = new Uint8Array(await plain.arrayBuffer());
    let at = bytes.indexOf(10) + 1;
    const files = JSON.parse(new TextDecoder().decode(bytes.subarray(0, at)));
    if (files.reduce((sum, f)=> sum + f[1], at) !== bytes.length) throw new Error('the file is not complete');
    const fs = ide.fs, dir = '/' + (into || n);
    try { fs.mkdir(dir); } catch(e){}
    for (const [name, len] of files){
      fs.writeFile(dir + '/' + name, bytes.subarray(at, at + len));
      at += len;
    }
    fs.writeFile(dir + '/.complete' + (into ? '_' + n : ''), '');
  }

  // The further packs of a folder, one after the other. A pack that does not
  // come is asked for again until it does: the game waits for it at a door.
  const following = {};
  async function follow(n){
    if (following[n]) return;
    following[n] = true;
    let more = [];
    try { more = Object.keys(JSON.parse(ide.fs.readFile('/' + n + '/packs.json', { encoding:'utf8' }))).sort(); } catch(e){}
    for (const part of more){
      for (let tries = 1; ; tries++){
        try { ide.fs.stat('/' + n + '/.complete_' + part); break; } catch(e){}
        try { await fetchPack(part, ()=>{}, n); }
        catch(e){ console.error('pack ' + part, e); await new Promise(r => setTimeout(r, Math.min(30000, 4000 * tries))); }
      }
    }
    following[n] = false;
  }

  // Brings the pack a path belongs to. Answers whether the path can be used;
  // tell(percent) hears how far it is.
  const ears = {};
  function need(path, tell){
    const n = nameOf(path);
    if (!n) return Promise.resolve(true);
    if (there(n)){ follow(n); return Promise.resolve(true); }
    (ears[n] = ears[n] || new Set());
    if (tell) ears[n].add(tell);
    if (!coming[n]) coming[n] = fetchPack(n, pct =>{ for (const f of ears[n]) f(pct); })
      .then(()=>{ follow(n); return true; }, e =>{ console.error('pack ' + n, e); return false; })
      .finally(()=>{ delete coming[n]; ears[n].clear(); });
    return coming[n];
  }
  const failed = path => PACKS[nameOf(path)].title + ' could not be loaded. Check the connection and try again.';

  // The same with its progress in the terminal.
  async function needInTerminal(path){
    const n = nameOf(path);
    if (!n) return true;
    if (there(n)){ follow(n); return true; }
    let shown = -5;
    const ok = await need(path, pct =>{ if (pct >= shown + 5){ shown = pct; ide.term.write('\r\x1b[2mloading ' + PACKS[n].title + ' ' + pct + '%\x1b[0m\x1b[K'); } });
    ide.term.write('\r\x1b[K' + (ok ? '' : '\x1b[31m' + failed(path) + '\x1b[0m\r\n'));
    return ok;
  }

  ide.beforeRun.push(({ dir })=>{
    // An editor starts at once; the files it can open come meanwhile.
    for (const n in PACKS) if (PACKS[n].wantedBy.includes(dir)) need('/' + n);
    return needInTerminal(dir + '/');
  });
  // ?prog=bunnies/bunnies
  ide.beforeStart.push(async ()=>{
    const prog = new URLSearchParams(location.search).get('prog');
    if (prog && !/^https?:/i.test(prog)) await needInTerminal('/' + prog.replace(/^\/+/, ''));
  });
  return { has: path => nameOf(path) !== null, need, failed };
})();
