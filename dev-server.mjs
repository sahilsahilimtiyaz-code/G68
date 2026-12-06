import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const ROOT = path.resolve(__dirname);
const PORT = Number(process.env.PORT) || 3000;

const ALLOWED_DIRS = ['shaders', 'engine', 'platform', 'android', 'cmake'];
const ALLOWED_ROOT_FILES = new Set(['CMakeLists.txt', 'AGENTS.md']);
const TEXT_EXTS = new Set([
  '.cpp', '.hpp', '.h', '.c', '.vert', '.frag', '.glsl', '.cmake',
  '.txt', '.md', '.kts', '.xml', '.kt', '.properties', '.json'
]);

function resolveSafePath(relPath) {
  if (typeof relPath !== 'string' || relPath.includes('\0')) return null;
  const cleaned = relPath.replace(/^\/+/, '');
  const full = path.resolve(ROOT, cleaned);
  if (full !== ROOT && !full.startsWith(ROOT + path.sep)) return null;
  const rel = path.relative(ROOT, full).replace(/\\/g, '/');
  if (ALLOWED_ROOT_FILES.has(rel)) return { full, rel };
  const top = rel.split('/')[0];
  if (ALLOWED_DIRS.includes(top)) return { full, rel };
  return null;
}

function collectFiles() {
  const results = [];
  for (const name of ALLOWED_ROOT_FILES) {
    const full = path.join(ROOT, name);
    if (fs.existsSync(full)) {
      const st = fs.statSync(full);
      results.push({ path: name, group: 'root', bytes: st.size });
    }
  }
  function walk(dirRel, group) {
    const abs = path.join(ROOT, dirRel);
    if (!fs.existsSync(abs)) return;
    for (const entry of fs.readdirSync(abs, { withFileTypes: true })) {
      if (entry.name.startsWith('.') || entry.name === 'build' || entry.name === 'gradle') continue;
      const childRel = `${dirRel}/${entry.name}`;
      if (entry.isDirectory()) {
        walk(childRel, group);
      } else if (TEXT_EXTS.has(path.extname(entry.name).toLowerCase())) {
        const st = fs.statSync(path.join(ROOT, childRel));
        results.push({ path: childRel, group, bytes: st.size });
      }
    }
  }
  for (const dir of ALLOWED_DIRS) {
    walk(dir, dir);
  }
  return results.sort((a, b) => a.path.localeCompare(b.path));
}

function listAudioAssets() {
  const dir = path.join(ROOT, 'assets', 'audio');
  if (!fs.existsSync(dir)) return [];
  return fs.readdirSync(dir)
    .filter((f) => f.toLowerCase().endsWith('.wav'))
    .sort()
    .map((name) => {
      const st = fs.statSync(path.join(dir, name));
      return { name, bytes: st.size, url: `/api/audio/${encodeURIComponent(name)}` };
    });
}

function inspectRifleGlb() {
  const glbPath = path.join(ROOT, 'assets', 'weapons', 'rifle.glb');
  if (!fs.existsSync(glbPath)) return { exists: false };
  const buf = fs.readFileSync(glbPath);
  if (buf.length < 20 || buf.toString('ascii', 0, 4) !== 'glTF') {
    return { exists: true, valid: false, bytes: buf.length };
  }
  const version = buf.readUInt32LE(4);
  const jsonLen = buf.readUInt32LE(12);
  const jsonType = buf.readUInt32LE(16);
  if (jsonType !== 0x4e4f534a || 20 + jsonLen > buf.length) {
    return { exists: true, valid: false, bytes: buf.length };
  }
  const gltf = JSON.parse(buf.toString('utf8', 20, 20 + jsonLen));
  const materials = (gltf.materials || []).map((m) => ({
    name: m.name || '(unnamed)',
    baseColor: m.pbrMetallicRoughness?.baseColorFactor || [1, 1, 1, 1],
    metallic: m.pbrMetallicRoughness?.metallicFactor ?? 1,
    roughness: m.pbrMetallicRoughness?.roughnessFactor ?? 1,
    hasBaseColorTex: Boolean(m.pbrMetallicRoughness?.baseColorTexture),
    hasMrTex: Boolean(m.pbrMetallicRoughness?.metallicRoughnessTexture),
    hasNormalTex: Boolean(m.normalTexture)
  }));
  const nodes = (gltf.nodes || []).map((n) => n.name).filter(Boolean);
  let triangles = 0;
  for (const mesh of gltf.meshes || []) {
    for (const prim of mesh.primitives || []) {
      if (typeof prim.indices === 'number' && gltf.accessors?.[prim.indices]) {
        triangles += Math.floor((gltf.accessors[prim.indices].count || 0) / 3);
      }
    }
  }
  return {
    exists: true,
    valid: true,
    version,
    bytes: buf.length,
    triangles,
    meshCount: (gltf.meshes || []).length,
    nodeCount: (gltf.nodes || []).length,
    textureCount: (gltf.textures || []).length,
    imageCount: (gltf.images || []).length,
    materials,
    nodes
  };
}

const HTML = `<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1" />
  <title>G68 Vulkan FPS Engine Inspector</title>
  <meta name="description" content="Mobile-first C++20 + Vulkan 1.1 FPS engine workspace inspector for shaders, C++ engine modules, GLB weapon assets, and weapon audio." />
  <meta property="og:title" content="G68 Vulkan FPS Engine Inspector" />
  <meta property="og:description" content="Mobile-first C++20 + Vulkan 1.1 FPS engine workspace inspector for shaders, C++ engine modules, GLB weapon assets, and weapon audio." />
  <style>
    :root {
      --bg: #0c0e11;
      --panel: #12151a;
      --panel-2: #171b22;
      --border: #262c36;
      --text: #e6ebf2;
      --muted: #8b95a5;
      --accent: #e03e2d;
      --amber: #e2a43b;
      --ok: #3fbf7f;
      --mono: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
      --sans: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    }
    * { box-sizing: border-box; }
    html, body {
      margin: 0; padding: 0; height: 100%;
      background: var(--bg); color: var(--text);
      font-family: var(--sans); font-size: 13px;
    }
    .app {
      display: grid;
      grid-template-rows: 52px 1fr;
      height: 100vh;
    }
    header {
      display: flex; align-items: center; justify-content: space-between;
      padding: 0 18px;
      background: var(--panel);
      border-bottom: 1px solid var(--border);
    }
    .brand {
      display: flex; align-items: center; gap: 12px;
      font-family: var(--mono); font-weight: 700; letter-spacing: 0.08em;
      font-size: 13px;
    }
    .reticle {
      width: 10px; height: 10px; border-radius: 50%;
      background: var(--accent);
      box-shadow: 0 0 10px rgba(224, 62, 45, 0.85);
    }
    .meta-strip {
      display: flex; gap: 18px; font-family: var(--mono);
      font-size: 11px; color: var(--muted);
    }
    .meta-strip strong { color: var(--text); font-weight: 600; }
    .workspace {
      display: grid;
      grid-template-columns: 270px 1fr 310px;
      min-height: 0;
    }
    @media (max-width: 1080px) {
      .workspace { grid-template-columns: 220px 1fr; }
      .right-pane { display: none; }
    }
    .pane {
      display: flex; flex-direction: column; min-height: 0;
      border-right: 1px solid var(--border);
      background: var(--panel);
    }
    .pane:last-child { border-right: none; }
    .pane-head {
      padding: 10px 12px;
      border-bottom: 1px solid var(--border);
      background: var(--panel-2);
      font-family: var(--mono); font-size: 11px;
      text-transform: uppercase; letter-spacing: 0.08em;
      color: var(--muted);
      display: flex; align-items: center; justify-content: space-between; gap: 8px;
    }
    .search {
      width: 100%; padding: 7px 10px;
      background: var(--bg); color: var(--text);
      border: 1px solid var(--border); border-radius: 3px;
      font-family: var(--mono); font-size: 12px;
      outline: none;
    }
    .search:focus { border-color: var(--amber); }
    .file-list {
      overflow-y: auto; flex: 1; padding: 6px 0;
    }
    .group-label {
      padding: 8px 12px 4px;
      font-family: var(--mono); font-size: 10px;
      text-transform: uppercase; letter-spacing: 0.1em;
      color: var(--amber);
    }
    .file-item {
      width: 100%; text-align: left; border: none; background: transparent;
      color: var(--text); padding: 6px 12px;
      font-family: var(--mono); font-size: 12px; cursor: pointer;
      display: flex; justify-content: space-between; align-items: center;
    }
    .file-item:hover { background: #1a2029; }
    .file-item.active { background: #202733; color: #fff; border-left: 2px solid var(--accent); padding-left: 10px; }
    .file-size { color: var(--muted); font-size: 10px; }
    .code-pane { background: var(--bg); }
    .code-scroll {
      flex: 1; overflow: auto; padding: 12px 0;
      font-family: var(--mono); font-size: 12px; line-height: 1.55;
    }
    .code-line {
      display: grid; grid-template-columns: 52px 1fr;
      padding: 0 14px 0 0;
    }
    .code-line:hover { background: rgba(255,255,255,0.025); }
    .ln {
      text-align: right; padding-right: 14px;
      color: #4f5866; user-select: none;
    }
    .lc { white-space: pre; color: #dbe2ec; }
    .right-scroll {
      overflow-y: auto; flex: 1; padding: 12px;
      display: flex; flex-direction: column; gap: 14px;
    }
    .section {
      border: 1px solid var(--border);
      background: var(--bg);
      padding: 10px 12px;
    }
    .section h3 {
      margin: 0 0 8px;
      font-family: var(--mono); font-size: 11px;
      text-transform: uppercase; letter-spacing: 0.08em;
      color: var(--amber);
    }
    .kv {
      display: grid; grid-template-columns: 1fr auto; gap: 4px 8px;
      font-family: var(--mono); font-size: 11px;
    }
    .kv span:nth-child(odd) { color: var(--muted); }
    .mat-row {
      display: flex; align-items: center; justify-content: space-between;
      padding: 5px 0; border-top: 1px solid #1c212a;
      font-family: var(--mono); font-size: 11px;
    }
    .swatch {
      width: 12px; height: 12px; border: 1px solid #444d5b;
      display: inline-block; margin-right: 6px; vertical-align: middle;
    }
    .audio-btn {
      width: 100%; display: flex; justify-content: space-between; align-items: center;
      background: var(--panel-2); color: var(--text);
      border: 1px solid var(--border); padding: 7px 10px; margin-bottom: 6px;
      font-family: var(--mono); font-size: 11px; cursor: pointer;
    }
    .audio-btn:hover { border-color: var(--accent); }
    .cmd-box {
      background: #080a0d; border: 1px solid var(--border);
      padding: 8px; font-family: var(--mono); font-size: 11px;
      color: #c8d2e0; overflow-x: auto; white-space: pre;
    }
  </style>
</head>
<body>
  <div class="app">
    <header>
      <div class="brand">
        <span class="reticle"></span>
        <span>G68 // VULKAN 1.1 MOBILE FPS ENGINE</span>
      </div>
      <div class="meta-strip">
        <span>TARGET <strong>Android arm64-v8a (API 28–36)</strong></span>
        <span>PIPELINE <strong>TBDR Forward + Prefiltered GGX IBL</strong></span>
        <span>MODE <strong>Native C++20 Workspace Preview</strong></span>
      </div>
    </header>

    <div class="workspace">
      <aside class="pane">
        <div class="pane-head"><span>Repository Files</span><span id="fileCount">0</span></div>
        <div style="padding: 8px; border-bottom: 1px solid var(--border);">
          <input id="filterInput" class="search" type="search" placeholder="Filter shaders / C++ / Gradle..." />
        </div>
        <div id="fileList" class="file-list"></div>
      </aside>

      <main class="pane code-pane">
        <div class="pane-head">
          <span id="activeFile">shaders/pbr_forward.frag</span>
          <span id="activeMeta">Loading...</span>
        </div>
        <div id="codeView" class="code-scroll"></div>
      </main>

      <aside class="pane right-pane">
        <div class="pane-head"><span>Live Asset & Build Inspector</span></div>
        <div class="right-scroll">
          <div class="section">
            <h3>assets/weapons/rifle.glb</h3>
            <div id="glbSummary" class="kv"></div>
            <div id="glbMaterials" style="margin-top: 8px;"></div>
          </div>

          <div class="section">
            <h3>Weapon Audio Assets (.wav)</h3>
            <div id="audioList"></div>
          </div>

          <div class="section">
            <h3>Build & Recompile Shaders</h3>
            <div class="cmd-box"># Android APK (recompiles SPIR-V)
cd android && ./gradlew assembleDebug

# Desktop Vulkan verification
cmake -B build-desktop -G Ninja
cmake --build build-desktop</div>
          </div>
        </div>
      </aside>
    </div>
  </div>

  <script>
    let allFiles = [];
    let currentFile = 'shaders/pbr_forward.frag';
    let currentAudio = null;

    function fmtBytes(n) {
      if (n < 1024) return n + ' B';
      return (n / 1024).toFixed(1) + ' KB';
    }

    function renderFileList(filterText) {
      const q = (filterText || '').trim().toLowerCase();
      const container = document.getElementById('fileList');
      container.textContent = '';
      const filtered = allFiles.filter((f) => !q || f.path.toLowerCase().includes(q));
      document.getElementById('fileCount').textContent = String(filtered.length);

      let lastGroup = '';
      for (const f of filtered) {
        if (f.group !== lastGroup) {
          lastGroup = f.group;
          const gl = document.createElement('div');
          gl.className = 'group-label';
          gl.textContent = lastGroup;
          container.appendChild(gl);
        }
        const btn = document.createElement('button');
        btn.className = 'file-item' + (f.path === currentFile ? ' active' : '');
        const nameSpan = document.createElement('span');
        nameSpan.textContent = f.path.includes('/') ? f.path.slice(f.path.indexOf('/') + 1) : f.path;
        nameSpan.title = f.path;
        const sizeSpan = document.createElement('span');
        sizeSpan.className = 'file-size';
        sizeSpan.textContent = fmtBytes(f.bytes);
        btn.appendChild(nameSpan);
        btn.appendChild(sizeSpan);
        btn.addEventListener('click', () => loadFile(f.path));
        container.appendChild(btn);
      }
    }

    async function loadFile(relPath) {
      currentFile = relPath;
      renderFileList(document.getElementById('filterInput').value);
      document.getElementById('activeFile').textContent = relPath;
      document.getElementById('activeMeta').textContent = 'Loading...';
      const res = await fetch('/api/file?path=' + encodeURIComponent(relPath));
      if (!res.ok) {
        document.getElementById('activeMeta').textContent = 'Error ' + res.status;
        return;
      }
      const text = await res.text();
      const lines = text.split(/\\r?\\n/);
      document.getElementById('activeMeta').textContent = lines.length + ' lines · ' + fmtBytes(text.length);
      const view = document.getElementById('codeView');
      view.textContent = '';
      const frag = document.createDocumentFragment();
      for (let i = 0; i < lines.length; i++) {
        const row = document.createElement('div');
        row.className = 'code-line';
        const ln = document.createElement('span');
        ln.className = 'ln';
        ln.textContent = String(i + 1);
        const lc = document.createElement('span');
        lc.className = 'lc';
        lc.textContent = lines[i] || ' ';
        row.appendChild(ln);
        row.appendChild(lc);
        frag.appendChild(row);
      }
      view.appendChild(frag);
      view.scrollTop = 0;
    }

    async function loadMeta() {
      const [filesRes, glbRes, audioRes] = await Promise.all([
        fetch('/api/files'),
        fetch('/api/glb'),
        fetch('/api/audio')
      ]);
      allFiles = await filesRes.json();
      renderFileList('');
      await loadFile(currentFile);

      const glb = await glbRes.json();
      const glbSum = document.getElementById('glbSummary');
      glbSum.textContent = '';
      if (glb.exists && glb.valid) {
        const rows = [
          ['File size', fmtBytes(glb.bytes)],
          ['Triangles', String(glb.triangles)],
          ['Meshes / Nodes', glb.meshCount + ' / ' + glb.nodeCount],
          ['Embedded Textures', String(glb.textureCount)],
          ['Embedded Images', String(glb.imageCount)]
        ];
        for (const [k, v] of rows) {
          const dk = document.createElement('span'); dk.textContent = k;
          const dv = document.createElement('span'); dv.textContent = v;
          glbSum.appendChild(dk); glbSum.appendChild(dv);
        }
        const matWrap = document.getElementById('glbMaterials');
        matWrap.textContent = '';
        for (const m of glb.materials) {
          const r = document.createElement('div');
          r.className = 'mat-row';
          const left = document.createElement('span');
          const sw = document.createElement('span');
          sw.className = 'swatch';
          const c = m.baseColor.map((x) => Math.round(Math.pow(Math.max(0, Math.min(1, x)), 1 / 2.2) * 255));
          sw.style.background = 'rgb(' + c[0] + ',' + c[1] + ',' + c[2] + ')';
          left.appendChild(sw);
          left.appendChild(document.createTextNode(m.name));
          const right = document.createElement('span');
          right.style.color = 'var(--muted)';
          right.textContent = 'M ' + m.metallic.toFixed(2) + ' · R ' + m.roughness.toFixed(2);
          r.appendChild(left);
          r.appendChild(right);
          matWrap.appendChild(r);
        }
      }

      const audioClips = await audioRes.json();
      const audioWrap = document.getElementById('audioList');
      audioWrap.textContent = '';
      for (const clip of audioClips) {
        const btn = document.createElement('button');
        btn.className = 'audio-btn';
        const left = document.createElement('span');
        left.textContent = '▶ ' + clip.name;
        const right = document.createElement('span');
        right.style.color = 'var(--muted)';
        right.textContent = fmtBytes(clip.bytes);
        btn.appendChild(left);
        btn.appendChild(right);
        btn.addEventListener('click', () => {
          if (currentAudio) { currentAudio.pause(); currentAudio = null; }
          currentAudio = new Audio(clip.url);
          currentAudio.play();
        });
        audioWrap.appendChild(btn);
      }
    }

    document.getElementById('filterInput').addEventListener('input', (e) => {
      renderFileList(e.target.value);
    });
    loadMeta();
  </script>
</body>
</html>`;

const server = http.createServer((req, res) => {
  const url = new URL(req.url || '/', `http://${req.headers.host || 'localhost'}`);

  if (req.method === 'GET' && (url.pathname === '/' || url.pathname === '/index.html')) {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    res.end(HTML);
    return;
  }

  if (req.method === 'GET' && url.pathname === '/api/files') {
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8' });
    res.end(JSON.stringify(collectFiles()));
    return;
  }

  if (req.method === 'GET' && url.pathname === '/api/glb') {
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8' });
    res.end(JSON.stringify(inspectRifleGlb()));
    return;
  }

  if (req.method === 'GET' && url.pathname === '/api/audio') {
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8' });
    res.end(JSON.stringify(listAudioAssets()));
    return;
  }

  if (req.method === 'GET' && url.pathname.startsWith('/api/audio/')) {
    const rawName = decodeURIComponent(url.pathname.slice('/api/audio/'.length));
    const safeName = path.basename(rawName);
    if (!safeName.toLowerCase().endsWith('.wav')) {
      res.writeHead(400); res.end('Bad audio request'); return;
    }
    const audioPath = path.resolve(ROOT, 'assets', 'audio', safeName);
    if (!audioPath.startsWith(path.resolve(ROOT, 'assets', 'audio') + path.sep) || !fs.existsSync(audioPath)) {
      res.writeHead(404); res.end('Audio not found'); return;
    }
    res.writeHead(200, { 'Content-Type': 'audio/wav' });
    fs.createReadStream(audioPath).pipe(res);
    return;
  }

  if (req.method === 'GET' && url.pathname === '/api/file') {
    const target = resolveSafePath(url.searchParams.get('path') || '');
    if (!target || !fs.existsSync(target.full) || !fs.statSync(target.full).isFile()) {
      res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
      res.end('File not found');
      return;
    }
    res.writeHead(200, { 'Content-Type': 'text/plain; charset=utf-8' });
    fs.createReadStream(target.full).pipe(res);
    return;
  }

  res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
  res.end('Not found');
});

server.listen(PORT, '0.0.0.0', () => {
  console.log(`G68 Engine Inspector listening on http://0.0.0.0:${PORT}`);
});
