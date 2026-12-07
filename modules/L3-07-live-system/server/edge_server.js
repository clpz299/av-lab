'use strict';
/*
 * edge_server.js —— 零依赖的 CDN 边缘节点（带本地缓存 + 按需回源）
 *
 * CDN（内容分发网络）的边缘节点部署在离用户更近的地方，缓存源站的内容：
 *   - 请求命中本地缓存（HIT） -> 直接返回，不回源，用户更快、源站更省；
 *   - 请求未命中（MISS）      -> 向源站回源拉取一份，落盘缓存后再返回。
 * 下一次同样的请求即命中，这就是「按需回源 + 边缘缓存」最小闭环。
 *
 * 本实现用 Node 内置 http + fs，零第三方依赖；统计两类计数：
 *   - edgeHits   边缘缓存命中次数（回源之外的服务次数）
 *   - edgeMiss   边缘缓存未命中次数
 *   - originHits 回源次数（= 向源站发起的拉取次数，正常等于 edgeMiss）
 *
 * 用法：
 *   node edge_server.js <originBaseUrl> <cacheDir> [port]   # port=0 由 OS 分配
 */
const http = require('http');
const fs = require('fs');
const path = require('path');

const MIME = {
  '.m3u8': 'application/vnd.apple.mpegurl',
  '.ts': 'video/mp2t',
  '.mp4': 'video/mp4',
};

function contentType(file) {
  return MIME[path.extname(file).toLowerCase()] || 'application/octet-stream';
}

function resolveSafe(root, urlPath) {
  const p = path.resolve(root, '.' + urlPath);
  if (p !== root && !p.startsWith(root + path.sep)) return null;
  return p;
}

// 向源站回源拉取一个 URL，成功返回 Buffer
function fetchFromOrigin(originBase, urlPath) {
  return new Promise((resolve, reject) => {
    const url = originBase.replace(/\/+$/, '') + urlPath;
    http.get(url, (res) => {
      if (res.statusCode !== 200) {
        res.resume();
        reject(new Error('origin status ' + res.statusCode));
        return;
      }
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => resolve(Buffer.concat(chunks)));
    }).on('error', reject);
  });
}

function createEdgeServer(originBase, cacheDir) {
  const cache = path.resolve(cacheDir);
  fs.mkdirSync(cache, { recursive: true });
  const stats = { edgeHits: 0, edgeMiss: 0, originHits: 0 };

  const server = http.createServer((req, res) => {
    if (req.method !== 'GET') {
      res.writeHead(405, { 'Content-Type': 'text/plain' });
      res.end('method not allowed');
      return;
    }
    const urlPath = decodeURIComponent((req.url || '/').split('?')[0]);
    const cacheFile = resolveSafe(cache, urlPath);
    if (!cacheFile) {
      res.writeHead(403, { 'Content-Type': 'text/plain' });
      res.end('forbidden');
      return;
    }

    fs.readFile(cacheFile, (err, data) => {
      // 命中：直接返回本地缓存，不回源
      if (!err) {
        stats.edgeHits++;
        res.writeHead(200, {
          'Content-Type': contentType(cacheFile),
          'Content-Length': data.length,
          'X-Cache': 'HIT',
          'X-Source': 'edge',
        });
        res.end(data);
        return;
      }

      // 未命中：回源拉取 -> 落盘缓存 -> 返回
      stats.edgeMiss++;
      stats.originHits++;
      fetchFromOrigin(originBase, urlPath).then((buf) => {
        fs.mkdirSync(path.dirname(cacheFile), { recursive: true });
        fs.writeFile(cacheFile, buf, (werr) => {
          if (werr) {
            res.writeHead(500, { 'Content-Type': 'text/plain' });
            res.end('cache write error');
            return;
          }
          res.writeHead(200, {
            'Content-Type': contentType(cacheFile),
            'Content-Length': buf.length,
            'X-Cache': 'MISS',
            'X-Source': 'edge',
          });
          res.end(buf);
        });
      }).catch((e) => {
        res.writeHead(502, { 'Content-Type': 'text/plain' });
        res.end('origin fetch failed: ' + e.message);
      });
    });
  });

  return {
    server,
    cacheDir: cache,
    // 供测试/上层读取当前计数快照
    getStats() { return Object.assign({}, stats); },
    listen(port, cb) {
      server.listen(port, '127.0.0.1', () => {
        const actual = server.address().port;
        if (cb) cb(actual);
      });
      return server;
    },
    close(cb) { server.close(() => { if (cb) cb(); }); },
  };
}

// 便捷入口：启动并打印 EdgeReady 与真实端口
function startEdgeServer(originBase, cacheDir, port, cb) {
  const edge = createEdgeServer(originBase, cacheDir);
  edge.listen(port, (actualPort) => {
    console.log(`EdgeReady http://127.0.0.1:${actualPort}`);
    if (cb) cb(actualPort);
  });
  return edge;
}

module.exports = { createEdgeServer, startEdgeServer };

if (require.main === module) {
  const originBase = process.argv[2] || process.env.ORIGIN_BASE || 'http://127.0.0.1:8621';
  const cacheDir = process.argv[3] || process.env.CACHE_DIR || './edge-cache';
  const port = Number(process.argv[4] || process.env.PORT || 8622);
  startEdgeServer(originBase, cacheDir, port, () => {});
}
