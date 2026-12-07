'use strict';
/*
 * origin_server.js —— 零依赖的 HTTP 源站（直播 CDN 的「源」）
 *
 * 在端到端直播链路里，主播端把码流推给「源站」，源站把流切成 HLS 分片
 * （.m3u8 播放列表 + 一串 .ts 切片）并对外提供 HTTP 访问。
 * 本文件只做「静态托管」这一件事：把 origin 目录下的 m3u8 / ts 用 HTTP 提供出去，
 * 供下层的 CDN 边缘节点按需回源拉取。
 *
 * 真实生产里源站还要负责收流（RTMP/SRT）与切片打包；本模块为聚焦 CDN 回源逻辑，
 * 素材由上层脚本用 ffmpeg 预生成到 origin 目录，源站仅负责分发。
 *
 * 用法：
 *   node origin_server.js <originDir> [port]   # port 省略默认 8621；port=0 由 OS 分配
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

// 把请求路径安全地映射到 root 目录下的文件，阻止 ../ 目录穿越
function resolveSafe(root, urlPath) {
  const p = path.resolve(root, '.' + urlPath);
  if (p !== root && !p.startsWith(root + path.sep)) return null;
  return p;
}

function createOriginServer(rootDir) {
  const root = path.resolve(rootDir);

  const server = http.createServer((req, res) => {
    if (req.method !== 'GET') {
      res.writeHead(405, { 'Content-Type': 'text/plain' });
      res.end('method not allowed');
      return;
    }
    const urlPath = decodeURIComponent((req.url || '/').split('?')[0]);
    const file = resolveSafe(root, urlPath);
    if (!file) {
      res.writeHead(403, { 'Content-Type': 'text/plain' });
      res.end('forbidden');
      return;
    }
    fs.readFile(file, (err, data) => {
      if (err) {
        res.writeHead(404, { 'Content-Type': 'text/plain' });
        res.end('not found');
        return;
      }
      res.writeHead(200, {
        'Content-Type': contentType(file),
        'Content-Length': data.length,
        'X-Source': 'origin',
      });
      res.end(data);
    });
  });

  return {
    server,
    root,
    // port=0 时由 OS 分配随机端口，并把真实端口经回调回传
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

// 便捷入口：启动并打印 OriginReady 与真实端口
function startOriginServer(dir, port, cb) {
  const origin = createOriginServer(dir);
  origin.listen(port, (actualPort) => {
    console.log(`OriginReady http://127.0.0.1:${actualPort}`);
    if (cb) cb(actualPort);
  });
  return origin;
}

module.exports = { createOriginServer, startOriginServer };

if (require.main === module) {
  const dir = process.argv[2] || process.env.ORIGIN_DIR || '.';
  const port = Number(process.argv[3] || process.env.PORT || 8621);
  startOriginServer(dir, port, () => {});
}
