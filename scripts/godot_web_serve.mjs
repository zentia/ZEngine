#!/usr/bin/env node
/** 设备侧静态服务：托管 Godot Web 导出产物，供 WebView 打开。
 *
 *  只用 Node 22 内置模块（workbuddy-android 的 proot 自带）。
 *    node scripts/godot_web_serve.mjs --dir /sdcard/Download/DSH-Go/godot-web --port 18082
 *  然后 WebView 打开 http://127.0.0.1:18082/（MainActivity.routeUrl 允许本机地址留在 WebView）。
 */
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const args = process.argv.slice(2);
const get = (n, d) => { const i = args.indexOf(n); return i >= 0 ? args[i + 1] : d; };
const DIR = path.resolve(get('--dir', '/sdcard/Download/DSH-Go/godot-web'));
const PORT = parseInt(get('--port', '18082'), 10);
const HOST = '127.0.0.1';

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
  '.pck': 'application/octet-stream',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.json': 'application/json',
  '.css': 'text/css',
  '.svg': 'image/svg+xml',
  '.ico': 'image/x-icon',
};

http.createServer((req, res) => {
  // Godot 的多线程 wasm 需要 SharedArrayBuffer，靠这两个头启用跨域隔离；
  // 单线程导出下也无害。
  res.setHeader('Cross-Origin-Opener-Policy', 'same-origin');
  res.setHeader('Cross-Origin-Embedder-Policy', 'require-corp');

  let urlPath;
  try {
    urlPath = decodeURIComponent(new URL(req.url, 'http://localhost').pathname);
  } catch {
    res.writeHead(400).end('bad request');
    return;
  }
  if (urlPath === '/') urlPath = '/index.html';
  const file = path.join(DIR, urlPath);
  if (!file.startsWith(DIR + path.sep)) {
    res.writeHead(403).end('forbidden');
    return;
  }
  fs.stat(file, (err, st) => {
    if (err || !st.isFile()) {
      res.writeHead(404).end('not found');
      return;
    }
    res.writeHead(200, {
      'Content-Type': MIME[path.extname(file).toLowerCase()] || 'application/octet-stream',
      'Content-Length': st.size,
    });
    fs.createReadStream(file).pipe(res);
  });
}).listen(PORT, HOST, () => {
  console.log(`Godot Web: http://${HOST}:${PORT}/ <- ${DIR}`);
});
