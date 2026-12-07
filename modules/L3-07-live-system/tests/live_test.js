'use strict';
/*
 * live_test.js —— L3-07 端到端直播系统（源站 -> CDN 边缘 -> 拉流）测试（零第三方依赖）
 *
 * 链路：
 *   1) 同进程启动 origin（源站，port=0 由 OS 分配）与 edge（CDN 边缘，port=0）；
 *   2) 从 edge 连续拉取 m3u8 与全部 ts：
 *        - 第一轮：边缘缓存为空 -> 全部 MISS，逐一回源；
 *        - 第二轮：全部 HIT，不再回源；
 *   3) 断言：首轮全 MISS、次轮全 HIT、两轮内容字节一致、任务完成后 edge 缓存目录有文件。
 *
 * 源站素材：优先使用环境变量 LIVE_ORIGIN_DIR 指定的目录（scripts/live_practice.ps1 用 ffmpeg
 * 生成的真实 HLS 已落到 build/_artifacts/L3-07-live-system/origin）；若该目录没有 m3u8，
 * 则生成一份最小合成素材（合法 m3u8 + 以 0x47 开头的确定性 ts 字节），使本测试可独立运行。
 *
 * 退出码：0 全部通过（打印 EdgeHits/EdgeMiss/OriginHits 与 live_practice PASS）；1 有失败。
 */
const http = require('http');
const fs = require('fs');
const path = require('path');
const { startOriginServer } = require('../server/origin_server');
const { startEdgeServer } = require('../server/edge_server');

const checks = [];
const record = (name, ok, detail = '') => {
  checks.push({ name, ok, detail });
  console.log(`${ok ? '[ok]  ' : '[FAIL]'} ${name}${detail ? '  -- ' + detail : ''}`);
};

const moduleDir = path.resolve(__dirname, '..');
const artifactsDir = path.resolve(moduleDir, '..', '..', 'build', '_artifacts', 'L3-07-live-system');
const originDir = process.env.LIVE_ORIGIN_DIR || path.join(artifactsDir, 'origin');
const cacheDir = process.env.LIVE_CACHE_DIR || path.join(artifactsDir, 'edge-cache');

// 确保源站目录有可用的 m3u8 + ts；无则生成最小合成素材
function ensureOrigin(dir) {
  const index = path.join(dir, 'index.m3u8');
  if (fs.existsSync(index)) return { generated: false };
  fs.mkdirSync(dir, { recursive: true });
  const segCount = 4;
  const segNames = [];
  for (let i = 0; i < segCount; i++) segNames.push(`seg_${String(i).padStart(3, '0')}.ts`);
  let m3u8 = '#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:0\n#EXT-X-PLAYLIST-TYPE:VOD\n';
  for (const n of segNames) m3u8 += `#EXTINF:1.000,\n${n}\n`;
  m3u8 += '#EXT-X-ENDLIST\n';
  fs.writeFileSync(index, m3u8);
  segNames.forEach((n, i) => {
    const len = 188 * (2 + i); // 188 字节整数倍，模拟 MPEG-TS 包结构
    const buf = Buffer.alloc(len, 0x40 + i);
    buf[0] = 0x47; // TS 同步字节
    fs.writeFileSync(path.join(dir, n), buf);
  });
  return { generated: true };
}

// 解析 m3u8 中的分片名（#EXTINF 后紧跟的非 # 非空行）
function parseSegments(m3u8Text) {
  const segs = [];
  const lines = m3u8Text.split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    if (lines[i].trim().startsWith('#EXTINF')) {
      for (let j = i + 1; j < lines.length; j++) {
        const cand = lines[j].trim();
        if (cand && !cand.startsWith('#')) { segs.push(cand); break; }
      }
    }
  }
  return segs;
}

function httpGet(base, urlPath) {
  return new Promise((resolve, reject) => {
    http.get(base + urlPath, (res) => {
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => {
        if (res.statusCode !== 200) { reject(new Error(`GET ${urlPath} -> ${res.statusCode}`)); return; }
        resolve({ body: Buffer.concat(chunks), headers: res.headers });
      });
    }).on('error', reject);
  });
}

(async () => {
  let origin;
  let edge;
  try {
    const ensured = ensureOrigin(originDir);
    record('源站素材就绪', fs.existsSync(path.join(originDir, 'index.m3u8')),
      ensured.generated ? 'generated synthetic HLS' : 'reuse existing HLS');

    // 清空上次遗留的边缘缓存，保证首轮全 MISS
    fs.rmSync(cacheDir, { recursive: true, force: true });

    const oPort = await new Promise((resolve) => { origin = startOriginServer(originDir, 0, resolve); });
    const ePort = await new Promise((resolve) => {
      edge = startEdgeServer(`http://127.0.0.1:${oPort}`, cacheDir, 0, resolve);
    });
    const edgeBase = `http://127.0.0.1:${ePort}`;

    // ---------- 第一轮：全部 MISS 回源 ----------
    const m3u8a = await httpGet(edgeBase, '/index.m3u8');
    const segs = parseSegments(m3u8a.body.toString('utf8'));
    record('m3u8 解析出分片', segs.length > 0, `segments=${segs.length}`);

    const firstSegs = new Map();
    for (const s of segs) {
      const r = await httpGet(edgeBase, '/' + s);
      firstSegs.set(s, r.body);
    }
    const reqCount = 1 + segs.length; // m3u8 一份 + 每个 ts 一份
    const st1 = edge.getStats();
    record('首轮全部 MISS 并回源',
      st1.edgeHits === 0 && st1.edgeMiss === reqCount && st1.originHits === reqCount,
      `EdgeHits=${st1.edgeHits} EdgeMiss=${st1.edgeMiss} OriginHits=${st1.originHits}`);

    // ---------- 第二轮：全部 HIT，不再回源 ----------
    const m3u8b = await httpGet(edgeBase, '/index.m3u8');
    const secondSegs = new Map();
    for (const s of segs) {
      const r = await httpGet(edgeBase, '/' + s);
      secondSegs.set(s, r.body);
    }
    const st2 = edge.getStats();
    record('次轮全部 HIT 且不再回源',
      st2.edgeHits === reqCount && st2.edgeMiss === reqCount && st2.originHits === reqCount,
      `EdgeHits=${st2.edgeHits} EdgeMiss=${st2.edgeMiss} OriginHits=${st2.originHits}`);

    // ---------- 两轮内容字节一致 ----------
    let same = m3u8a.body.equals(m3u8b.body);
    for (const s of segs) same = same && firstSegs.get(s).equals(secondSegs.get(s));
    record('两轮拉取内容字节一致', same, `m3u8 + ${segs.length} ts`);

    // ---------- 任务完成后 edge 缓存目录有文件 ----------
    const cached = fs.readdirSync(cacheDir).filter((f) => f.endsWith('.m3u8') || f.endsWith('.ts'));
    record('edge 缓存目录已落盘文件', cached.length === reqCount, `cacheFiles=${cached.length}`);

    // ASCII 键值统计（便于脚本/人工核对）
    console.log(`EdgeHits:${st2.edgeHits}`);
    console.log(`EdgeMiss:${st2.edgeMiss}`);
    console.log(`OriginHits:${st2.originHits}`);
  } catch (e) {
    record('未捕获异常', false, e.message);
  } finally {
    await new Promise((res) => (edge ? edge.close(res) : res()));
    await new Promise((res) => (origin ? origin.close(res) : res()));
  }

  const ok = checks.every((c) => c.ok);
  console.log(ok ? 'live_practice PASS' : 'live_practice FAIL');
  process.exit(ok ? 0 : 1);
})();
