#!/usr/bin/env node
// github_upload.js - upload the source tree to GitHub via the Git Data API.
//
// Usage (env GH_TOKEN must contain a token with contents:write):
//   node tools/github_upload.js <owner> <repo> [branch]
//
// The script never stores the token; it only reads it from the environment.
// Blobs are cached in tools/.blob_cache.json, and the tree is built
// incrementally per directory (GitHub rejects very large single tree requests).

const fs = require('fs');
const crypto = require('crypto');
const path = require('path');
const https = require('https');
const http = require('http');
const tls = require('tls');

const OWNER = process.argv[2] || 'weakestan';
const REPO = process.argv[3] || '7zip-FreeArc';
const BRANCH = process.argv[4] || 'main';
const TOKEN = process.env.GH_TOKEN;
if (!TOKEN) {
  console.error('GH_TOKEN is not set');
  process.exit(1);
}

const ROOT = path.resolve(__dirname, '..');
const API = 'api.github.com';
const CACHE_FILE = path.join(__dirname, '.blob_cache.json');
const REQUEST_DELAY_MS = 90;

const EXCLUDE_DIRS = [
  'build/',
  'Octans/',
  '_src/',
  'tests/_work/',
  'node_modules/',
  '.git/',
];
const EXCLUDE_DIR_NAMES = new Set(['b']); // 7zip build output dirs (鈥?b/g, 鈥?b/dll)
const EXCLUDE_EXT = new Set(['.o', '.a', '.exe', '.dll', '.obj', '.pdb', '.ilk', '.exp', '.lib', '.bin', '.7z', '.arc', '.zip', '.gz', '.xz', '.zst', '.rar', '.iso']);
const EXCLUDE_FILES = new Set(['tools/.blob_cache.json']);

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// Optional HTTP CONNECT proxy: HTTPS_PROXY=http://host:port
const PROXY = process.env.HTTPS_PROXY || process.env.HTTP_PROXY || '';
let PROXY_HOST = '';
let PROXY_PORT = 0;
if (PROXY) {
  const m = /^(?:https?:\/\/)?([^/:]+):(\d+)/.exec(PROXY);
  if (m) {
    PROXY_HOST = m[1];
    PROXY_PORT = parseInt(m[2], 10);
    console.log(`proxy: ${PROXY_HOST}:${PROXY_PORT}`);
  }
}

function createProxyConnection(host, port) {
  return new Promise((resolve, reject) => {
    const req = http.request({
      host: PROXY_HOST,
      port: PROXY_PORT,
      method: 'CONNECT',
      path: `${host}:${port}`,
      headers: { Host: `${host}:${port}` },
      timeout: 30000,
    });
    req.on('connect', (res, socket) => {
      if (res.statusCode !== 200) {
        socket.destroy();
        reject(new Error('proxy CONNECT status ' + res.statusCode));
        return;
      }
      const secure = tls.connect({ socket, servername: host });
      secure.on('secureConnect', () => resolve(secure));
      secure.on('error', reject);
    });
    req.on('error', reject);
    req.on('timeout', () => req.destroy(new Error('proxy timeout')));
    req.end();
  });
}

function dechunk(buf) {
  let out = Buffer.alloc(0);
  let pos = 0;
  for (;;) {
    const nl = buf.indexOf('\r\n', pos);
    if (nl < 0) break;
    const size = parseInt(buf.slice(pos, nl).toString(), 16);
    if (!size) break;
    out = Buffer.concat([out, buf.slice(nl + 2, nl + 2 + size)]);
    pos = nl + 2 + size + 2;
  }
  return out;
}

// Minimal HTTP/1.1 client over a proxy CONNECT tunnel (the built-in https
// request does not honour HTTPS_PROXY by itself).
async function proxyHttp(method, apiPath, body) {
  const socket = await createProxyConnection(API, 443);
  const data = body ? JSON.stringify(body) : '';
  const lines = [
    `${method} ${apiPath} HTTP/1.1`,
    `Host: ${API}`,
    'User-Agent: 7zip-FreeArc-uploader',
    `Authorization: Bearer ${TOKEN}`,
    'Accept: application/vnd.github+json',
    'X-GitHub-Api-Version: 2022-11-28',
  ];
  if (body) {
    lines.push('Content-Type: application/json');
    lines.push(`Content-Length: ${Buffer.byteLength(data)}`);
  }
  lines.push('Connection: close', '', '');
  return new Promise((resolve, reject) => {
    let buf = Buffer.alloc(0);
    let settled = false;
    const finish = () => {
      if (settled) return;
      settled = true;
      try {
        const sep = buf.indexOf('\r\n\r\n');
        if (sep < 0) throw new Error('bad response');
        const head = buf.slice(0, sep).toString('latin1');
        const status = parseInt(head.split(' ')[1], 10);
        let payload = buf.slice(sep + 4);
        if (/transfer-encoding:\s*chunked/i.test(head)) payload = dechunk(payload);
        const raw = payload.toString('utf8');
        let json = null;
        try { json = raw ? JSON.parse(raw) : null; } catch (e) { /* ignore */ }
        resolve({ status, json, raw });
      } catch (e) {
        reject(e);
      }
    };
    socket.on('data', (d) => { buf = Buffer.concat([buf, d]); });
    socket.on('end', finish);
    socket.on('close', finish);
    socket.on('error', reject);
    socket.write(lines.join('\r\n') + data);
    setTimeout(() => {
      if (!settled) {
        settled = true;
        socket.destroy();
        reject(new Error('timeout'));
      }
    }, 120000);
  });
}

function walk(dir, out) {
  for (const ent of fs.readdirSync(dir, { withFileTypes: true })) {
    const abs = path.join(dir, ent.name);
    const rel = path.relative(ROOT, abs).split(path.sep).join('/');
    if (ent.isDirectory()) {
      if (EXCLUDE_DIR_NAMES.has(ent.name)) continue;
      if (EXCLUDE_DIRS.some((d) => rel === d.slice(0, -1) || rel.startsWith(d))) continue;
      walk(abs, out);
    } else if (ent.isFile()) {
      if (EXCLUDE_DIRS.some((d) => rel.startsWith(d))) continue;
      if (EXCLUDE_FILES.has(rel)) continue;
      if (EXCLUDE_EXT.has(path.extname(ent.name).toLowerCase())) continue;
      out.push({ rel, abs });
    }
  }
}

async function request(method, apiPath, body, attempt = 0) {
  if (PROXY_HOST) {
    let res;
    try {
      res = await proxyHttp(method, apiPath, body);
    } catch (e) {
      if (attempt < 10) {
        const wait = Math.min(120000, 3000 * Math.pow(2, attempt));
        console.error(`  retry(proxy ${e.message}) ${method} ${apiPath} in ${wait}ms`);
        await sleep(wait);
        return request(method, apiPath, body, attempt + 1);
      }
      throw e;
    }
    if (res.status >= 200 && res.status < 300)
      return res.json;
    const isSecondary = res.status === 403 && /secondary rate limit|abuse/i.test(res.raw || '');
    const retryable = res.status === 429 || res.status === 502 || res.status === 503 || res.status === 504 || isSecondary;
    if (retryable && attempt < 10) {
      const wait = Math.min(120000, 10000 * Math.pow(2, attempt));
      console.error(`  retry(${res.status}) ${method} ${apiPath} in ${wait}ms`);
      await sleep(wait);
      return request(method, apiPath, body, attempt + 1);
    }
    throw new Error(`${method} ${apiPath} -> ${res.status}: ${(res.raw || '').slice(0, 400)}`);
  }

  return new Promise((resolve, reject) => {
    const data = body ? JSON.stringify(body) : null;
    const req = https.request({
      hostname: API,
      path: apiPath,
      method,
      agent: false,
      headers: {
        'User-Agent': '7zip-FreeArc-uploader',
        Authorization: 'Bearer ' + TOKEN,
        Accept: 'application/vnd.github+json',
        'X-GitHub-Api-Version': '2022-11-28',
        ...(data ? { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(data) } : {}),
      },
    }, (res) => {
      let buf = '';
      res.on('data', (d) => { buf += d; });
      res.on('end', () => {
        let json = null;
        try { json = buf ? JSON.parse(buf) : null; } catch (e) { /* ignore */ }
        if (res.statusCode >= 200 && res.statusCode < 300) {
          resolve(json);
          return;
        }
        const isSecondary = res.statusCode === 403 && /secondary rate limit|abuse/i.test(buf);
        const retryable = res.statusCode === 429 || res.statusCode === 502 || res.statusCode === 503 || res.statusCode === 504 || isSecondary;
        if (retryable && attempt < 10) {
          const retryAfter = parseInt(res.headers['retry-after'] || '0', 10);
          const wait = retryAfter > 0 ? retryAfter * 1000 : Math.min(120000, 10000 * Math.pow(2, attempt));
          console.error(`  retry(${res.statusCode}) ${method} ${apiPath} in ${wait}ms`);
          setTimeout(() => request(method, apiPath, body, attempt + 1).then(resolve, reject), wait);
          return;
        }
        reject(new Error(`${method} ${apiPath} -> ${res.statusCode}: ${buf.slice(0, 400)}`));
      });
    });
    req.on('error', (err) => {
      if (attempt < 10) {
        const wait = Math.min(120000, 3000 * Math.pow(2, attempt));
        console.error(`  retry(${err.message}) ${method} ${apiPath} in ${wait}ms`);
        setTimeout(() => request(method, apiPath, body, attempt + 1).then(resolve, reject), wait);
        return;
      }
      reject(err);
    });
    req.setTimeout(120000, () => req.destroy(new Error('timeout')));
    if (data) req.write(data);
    req.end();
  });
}

function loadCache() {
  try { return JSON.parse(fs.readFileSync(CACHE_FILE, 'utf8')); } catch (e) { return {}; }
}
function saveCache(cache) {
  fs.writeFileSync(CACHE_FILE, JSON.stringify(cache, null, 0));
}

(async () => {
  const files = [];
  walk(ROOT, files);
  files.sort((a, b) => (a.rel < b.rel ? -1 : a.rel > b.rel ? 1 : 0));
  console.log(`files: ${files.length}`);

  const cache = loadCache();
  let created = 0;
  let reused = 0;
  const blobSha = {};

  for (let i = 0; i < files.length; i++) {
    const f = files[i];
    const raw = fs.readFileSync(f.abs);
    const cacheKey = f.rel + '|' + crypto.createHash('sha1').update(raw).digest('hex');
    if (cache[cacheKey]) {
      blobSha[f.rel] = cache[cacheKey];
      reused++;
      continue;
    }
    await sleep(REQUEST_DELAY_MS);
    const content = raw.toString('base64');
    const res = await request('POST', `/repos/${OWNER}/${REPO}/git/blobs`, { content, encoding: 'base64' });
    blobSha[f.rel] = res.sha;
    cache[cacheKey] = res.sha;
    created++;
    if (created % 100 === 0) {
      saveCache(cache);
      console.log(`  blobs: created=${created} reused=${reused} (${i + 1}/${files.length})`);
      await sleep(1000);
    }
  }
  saveCache(cache);
  console.log(`blobs ready: created=${created} reused=${reused}`);

  // Build the tree incrementally, one tree object per directory.
  const dirs = new Map(); // dir -> { files: [{name, sha}], subdirs: Set }
  function dirNode(dir) {
    if (!dirs.has(dir)) dirs.set(dir, { files: [], subdirs: new Set() });
    return dirs.get(dir);
  }
  dirNode('');
  for (const f of files) {
    const rel = f.rel;
    const slash = rel.lastIndexOf('/');
    const dir = slash < 0 ? '' : rel.slice(0, slash);
    const name = slash < 0 ? rel : rel.slice(slash + 1);
    dirNode(dir).files.push({ name, sha: blobSha[rel] });
    const parts = dir === '' ? [] : dir.split('/');
    let cur = '';
    for (const p of parts) {
      dirNode(cur).subdirs.add(p);
      cur = cur === '' ? p : cur + '/' + p;
    }
  }

  async function makeTree(dir) {
    const node = dirs.get(dir) || { files: [], subdirs: new Set() };
    const entries = node.files.map((f) => ({ path: f.name, mode: '100644', type: 'blob', sha: f.sha }));
    for (const sub of node.subdirs) {
      const subPath = dir === '' ? sub : dir + '/' + sub;
      const sha = await makeTree(subPath);
      entries.push({ path: sub, mode: '040000', type: 'tree', sha });
    }
    await sleep(REQUEST_DELAY_MS);
    const res = await request('POST', `/repos/${OWNER}/${REPO}/git/trees`, { tree: entries });
    return res.sha;
  }

  console.log('building trees...');
  const rootTree = await makeTree('');

  // Base commit (the repository may be empty).
  let baseSha = null;
  try {
    const ref = await request('GET', `/repos/${OWNER}/${REPO}/git/ref/heads/${BRANCH}`);
    baseSha = ref.object.sha;
  } catch (e) {
    console.log('repository is empty, creating an initial commit...');
    const res = await request('PUT', `/repos/${OWNER}/${REPO}/contents/.gitkeep`, {
      message: 'Initial commit',
      content: '',
      branch: BRANCH,
    });
    baseSha = res.commit.sha;
  }
  console.log('base commit:', baseSha);

  const message = [
    '7-Zip 26.06 + FreeArc (.arc) support',
    '',
    '- ARC archive handler: read/write/update, streamed 64-bit I/O',
    '- FreeArc codecs (rep/lzma/ppmd/grzip/tor/tta/mm/4x4) and filters',
    '- Encryption: -p / -hp create and decrypt (AES/Blowfish/Serpent/Twofish)',
    '- Chinese GUI (7zFM/7zG) with ARC encryption controls',
    '- Sources: 7-Zip (LGPL) and freearc-c (GPLv2); overall GPLv2, see NOTICE.md',
  ].join('\n');
  const commit = await request('POST', `/repos/${OWNER}/${REPO}/git/commits`, {
    message,
    tree: rootTree,
    parents: [baseSha],
  });

  try {
    await request('PATCH', `/repos/${OWNER}/${REPO}/git/refs/heads/${BRANCH}`, { sha: commit.sha, force: true });
  } catch (e) {
    await request('POST', `/repos/${OWNER}/${REPO}/git/refs`, { ref: `refs/heads/${BRANCH}`, sha: commit.sha });
  }

  console.log('commit:', commit.sha);
  console.log(`https://github.com/${OWNER}/${REPO}/tree/${BRANCH}`);
})().catch((e) => {
  console.error('FAILED:', e.message);
  process.exit(1);
});
