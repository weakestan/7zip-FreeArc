#!/usr/bin/env node
// github_release.js - create a GitHub release and upload binary assets.
//
// Usage (env GH_TOKEN required, optional HTTPS_PROXY):
//   node tools/github_release.js <owner> <repo> <tag> <name> <bodyFile> <asset>...

const fs = require('fs');
const path = require('path');
const https = require('https');
const http = require('http');
const tls = require('tls');

const OWNER = process.argv[2];
const REPO = process.argv[3];
const TAG = process.argv[4];
const NAME = process.argv[5];
const BODY_FILE = process.argv[6];
const ASSETS = process.argv.slice(7);
const TOKEN = process.env.GH_TOKEN;
if (!TOKEN || !OWNER || !REPO || !TAG || !NAME || !BODY_FILE) {
  console.error('usage: node tools/github_release.js owner repo tag name bodyFile asset...');
  process.exit(1);
}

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

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function connectProxy(host, port) {
  return new Promise((resolve, reject) => {
    const req = http.request({
      host: PROXY_HOST, port: PROXY_PORT, method: 'CONNECT',
      path: `${host}:${port}`, headers: { Host: `${host}:${port}` }, timeout: 30000,
    });
    req.on('connect', (res, socket) => {
      if (res.statusCode !== 200) { socket.destroy(); reject(new Error('CONNECT ' + res.statusCode)); return; }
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

async function httpRequest(host, method, pathAndQuery, headers, bodyBuf, attempt = 0) {
  let socket = null;
  if (PROXY_HOST) {
    try {
      socket = await connectProxy(host, 443);
    } catch (e) {
      if (attempt < 6) {
        const wait = Math.min(60000, 3000 * Math.pow(2, attempt));
        console.error(`  retry(proxy ${e.message}) in ${wait}ms`);
        await sleep(wait);
        return httpRequest(host, method, pathAndQuery, headers, bodyBuf, attempt + 1);
      }
      throw e;
    }
  }

  const lines = [
    `${method} ${pathAndQuery} HTTP/1.1`,
    `Host: ${host}`,
    `User-Agent: 7zip-FreeArc-release`,
    `Authorization: Bearer ${TOKEN}`,
    `Accept: application/vnd.github+json`,
    `X-GitHub-Api-Version: 2022-11-28`,
  ];
  for (const [k, v] of Object.entries(headers)) lines.push(`${k}: ${v}`);
  if (bodyBuf) lines.push(`Content-Length: ${bodyBuf.length}`);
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
        resolve({ status, json, raw, head });
      } catch (e) { reject(e); }
    };
    socket.on('data', (d) => { buf = Buffer.concat([buf, d]); });
    socket.on('end', finish);
    socket.on('close', finish);
    socket.on('error', reject);
    socket.write(lines.join('\r\n'));
    if (bodyBuf) socket.write(bodyBuf);
    setTimeout(() => {
      if (!settled) { settled = true; socket.destroy(); reject(new Error('timeout')); }
    }, 600000);
  });
}

async function request(host, method, pathAndQuery, headers, body, attempt = 0) {
  const bodyBuf = body ? Buffer.from(JSON.stringify(body)) : null;
  const h = bodyBuf ? { 'Content-Type': 'application/json', ...headers } : headers;
  const res = await httpRequest(host, method, pathAndQuery, h, bodyBuf);
  if (res.status >= 200 && res.status < 300) return res.json;
  if ((res.status === 429 || res.status >= 500 || res.status === 403) && attempt < 6) {
    const wait = Math.min(120000, 5000 * Math.pow(2, attempt));
    console.error(`  retry(${res.status}) ${method} ${pathAndQuery} in ${wait}ms`);
    await sleep(wait);
    return request(host, method, pathAndQuery, headers, body, attempt + 1);
  }
  throw new Error(`${method} ${pathAndQuery} -> ${res.status}: ${res.raw.slice(0, 500)}`);
}

(async () => {
  const body = fs.readFileSync(BODY_FILE, 'utf8');
  console.log('creating release...');
  let release;
  try {
    release = await request('api.github.com', 'POST', `/repos/${OWNER}/${REPO}/releases`, {}, {
      tag_name: TAG,
      name: NAME,
      body,
      draft: false,
      prerelease: false,
      target_commitish: 'main',
    });
  } catch (e) {
    if (String(e.message).includes('422')) {
      console.error('release/tag already exists:', e.message);
      process.exit(1);
    }
    throw e;
  }
  console.log('release id:', release.id, 'url:', release.html_url);

  for (const assetPath of ASSETS) {
    const name = path.basename(assetPath);
    const data = fs.readFileSync(assetPath);
    console.log(`uploading ${name} (${data.length} bytes)...`);
    const res = await httpRequest('uploads.github.com', 'POST',
      `/repos/${OWNER}/${REPO}/releases/${release.id}/assets?name=${encodeURIComponent(name)}`,
      { 'Content-Type': 'application/octet-stream' }, data);
    if (res.status < 200 || res.status >= 300)
      throw new Error(`asset ${name} -> ${res.status}: ${res.raw.slice(0, 400)}`);
    console.log(`  ok ${res.json.name} ${res.json.size} bytes`);
  }

  console.log('done:', release.html_url);
})().catch((e) => {
  console.error('FAILED:', e.message);
  process.exit(1);
});
