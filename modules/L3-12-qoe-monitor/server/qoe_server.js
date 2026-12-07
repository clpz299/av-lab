'use strict';
/*
 * qoe_server.js —— 零依赖的 QoE（体验质量）监控服务
 *
 * 为什么需要 QoE 监控？
 *   音视频通话/直播的"质量"不能只看是否连通，还要看用户实际体验：
 *   画面是否卡顿、有没有花屏（丢包）、声音是否断续、首帧等多久。
 *   这些体验指标统称 QoE（Quality of Experience），与之相对的是网络层的
 *   QoS（Quality of Service，带宽/时延/抖动等）。
 *
 *   实现方式：客户端周期性地把从 getStats() 采到的统计量上报给服务端，
 *   服务端按会话累计，再换算成人类可读的 QoE 指标并暴露出来供看板展示。
 *
 * 上报样本字段（均为累计计数器，与 WebRTC getStats 的 inbound-rtp 对应）：
 *   sessionId       会话标识
 *   timestamp       采样时刻（ms），用于计算码率与卡顿检测
 *   bytesReceived   已接收字节数（累计）        -> 平均码率
 *   packetsReceived 已接收包数（累计）          -> 丢包率分母
 *   packetsLost     已丢包数（累计）            -> 丢包率分子
 *   jitter          抖动（ms）                  -> 平均/最大抖动
 *   framesDecoded   已解码帧数（累计）          -> 卡顿检测（是否推进）
 *   framesDropped   已丢帧数（累计）
 *   firstFrameMs    首帧渲染耗时（ms）
 *
 * 指标口径（见 README）：
 *   avgBitrateKbps = 总字节 * 8 / 总时长(ms)     （bits/ms 恰为 kbit/s）
 *   lossRate       = 丢包 / (丢包 + 收包) * 100%
 *   stallCount     = 相邻样本间 framesDecoded 未推进（冻结）的区间数
 *   stallRatio     = 冻结区间 / 总区间 * 100%
 *   mos            = 由丢包/抖动/卡顿加权扣分的简化 MOS 估计
 *
 * 用法：
 *   node qoe_server.js [port]        # 省略时默认 8622；port=0 由 OS 分配随机端口
 */
const http = require('http');
const fs = require('fs');
const path = require('path');

const WEB_DIR = path.join(__dirname, '..', 'web');
const DASHBOARD = path.join(WEB_DIR, 'dashboard.html');
const MAX_BODY = 1024 * 1024; // 单次上报体上限 1MB，防止恶意大包

function round(n, digits) {
  const f = Math.pow(10, digits);
  return Math.round(n * f) / f;
}

// 简化 MOS 估计：以 4.5 为无损伤基准，按丢包/抖动/卡顿扣分，钳制到 [1, 5]
function estimateMos(stats) {
  const lossPenalty = Math.min(stats.lossRate * 0.15, 2.0);   // 每 1% 丢包扣 0.15
  const jitterPenalty = Math.min(stats.avgJitterMs * 0.02, 1.0); // 每 1ms 抖动扣 0.02
  const stallPenalty = Math.min(stats.stallRatio * 0.02, 1.5);   // 每 1% 卡顿扣 0.02
  const mos = 4.5 - lossPenalty - jitterPenalty - stallPenalty;
  return round(Math.max(1.0, Math.min(5.0, mos)), 2);
}

function grade(mos) {
  if (mos >= 4.0) return 'good';
  if (mos >= 3.0) return 'fair';
  if (mos >= 2.0) return 'poor';
  return 'bad';
}

function createQoeServer() {
  // sessionId -> 累计状态
  const sessions = new Map();

  function getSession(id) {
    let s = sessions.get(id);
    if (!s) {
      s = {
        sessionId: id,
        sampleCount: 0,
        intervals: 0,
        last: null,
        totalBytes: 0,
        totalReceived: 0,
        totalLost: 0,
        totalDecoded: 0,
        totalDropped: 0,
        totalTimeMs: 0,
        frozenIntervals: 0,
        jitterSum: 0,
        jitterCount: 0,
        maxJitter: 0,
        firstFrameMs: null,
      };
      sessions.set(id, s);
    }
    return s;
  }

  // 吞入一个样本：用相邻样本的差值（delta）累计，避免把累计计数器直接相加
  function ingest(sample) {
    if (!sample || typeof sample !== 'object') return null;
    const id = String(sample.sessionId != null ? sample.sessionId : 'default');
    const s = getSession(id);
    s.sampleCount++;

    const jitter = Number(sample.jitter);
    if (Number.isFinite(jitter)) {
      s.jitterSum += jitter;
      s.jitterCount++;
      if (jitter > s.maxJitter) s.maxJitter = jitter;
    }
    const ff = Number(sample.firstFrameMs);
    if (Number.isFinite(ff) && ff > 0) {
      if (s.firstFrameMs === null || ff < s.firstFrameMs) s.firstFrameMs = ff;
    }

    const cur = {
      timestamp: Number(sample.timestamp) || 0,
      bytesReceived: Number(sample.bytesReceived) || 0,
      packetsReceived: Number(sample.packetsReceived) || 0,
      packetsLost: Number(sample.packetsLost) || 0,
      framesDecoded: Number(sample.framesDecoded) || 0,
      framesDropped: Number(sample.framesDropped) || 0,
    };

    if (s.last) {
      const dTime = cur.timestamp - s.last.timestamp;
      if (dTime > 0) {
        const dBytes = cur.bytesReceived - s.last.bytesReceived;
        const dRecv = cur.packetsReceived - s.last.packetsReceived;
        const dLost = cur.packetsLost - s.last.packetsLost;
        const dDecoded = cur.framesDecoded - s.last.framesDecoded;
        const dDropped = cur.framesDropped - s.last.framesDropped;

        s.intervals++;
        s.totalTimeMs += dTime;
        if (dBytes > 0) s.totalBytes += dBytes;
        if (dRecv > 0) s.totalReceived += dRecv;
        if (dLost > 0) s.totalLost += dLost;
        if (dDecoded > 0) s.totalDecoded += dDecoded;
        if (dDropped > 0) s.totalDropped += dDropped;
        // 时间在走、解码帧数却没推进 = 这一区间画面冻结（卡顿）
        if (dDecoded === 0) s.frozenIntervals++;
      }
    }
    s.last = cur;
    return metricsOf(s);
  }

  function metricsOf(s) {
    const avgBitrateKbps = s.totalTimeMs > 0 ? (s.totalBytes * 8) / s.totalTimeMs : 0;
    const totalPkts = s.totalLost + s.totalReceived;
    const lossRate = totalPkts > 0 ? (s.totalLost / totalPkts) * 100 : 0;
    const stallCount = s.frozenIntervals;
    const stallRatio = s.intervals > 0 ? (s.frozenIntervals / s.intervals) * 100 : 0;
    const avgJitterMs = s.jitterCount > 0 ? s.jitterSum / s.jitterCount : 0;
    const mos = estimateMos({ lossRate, avgJitterMs, stallRatio });
    return {
      sessionId: s.sessionId,
      sampleCount: s.sampleCount,
      intervals: s.intervals,
      avgBitrateKbps: round(avgBitrateKbps, 2),
      lossRate: round(lossRate, 3),
      stallCount,
      stallRatio: round(stallRatio, 2),
      avgJitterMs: round(avgJitterMs, 2),
      maxJitterMs: round(s.maxJitter, 2),
      firstFrameMs: s.firstFrameMs === null ? null : round(s.firstFrameMs, 2),
      totalBytes: s.totalBytes,
      totalReceived: s.totalReceived,
      totalLost: s.totalLost,
      totalDecoded: s.totalDecoded,
      totalDropped: s.totalDropped,
      mos,
      quality: grade(mos),
    };
  }

  // 汇总所有会话，得到一份全局指标
  function aggregate() {
    let bytes = 0; let timeMs = 0; let lost = 0; let recv = 0; let decoded = 0;
    let dropped = 0; let intervals = 0; let frozen = 0; let jitterSum = 0; let jitterCount = 0;
    for (const s of sessions.values()) {
      bytes += s.totalBytes; timeMs += s.totalTimeMs; lost += s.totalLost; recv += s.totalReceived;
      decoded += s.totalDecoded; dropped += s.totalDropped; intervals += s.intervals;
      frozen += s.frozenIntervals; jitterSum += s.jitterSum; jitterCount += s.jitterCount;
    }
    const avgBitrateKbps = timeMs > 0 ? (bytes * 8) / timeMs : 0;
    const totalPkts = lost + recv;
    const lossRate = totalPkts > 0 ? (lost / totalPkts) * 100 : 0;
    const stallRatio = intervals > 0 ? (frozen / intervals) * 100 : 0;
    const avgJitterMs = jitterCount > 0 ? jitterSum / jitterCount : 0;
    const mos = estimateMos({ lossRate, avgJitterMs, stallRatio });
    return {
      sessionCount: sessions.size,
      avgBitrateKbps: round(avgBitrateKbps, 2),
      lossRate: round(lossRate, 3),
      stallCount: frozen,
      stallRatio: round(stallRatio, 2),
      avgJitterMs: round(avgJitterMs, 2),
      mos,
      quality: grade(mos),
    };
  }

  function snapshot() {
    const list = {};
    for (const id of sessions.keys()) list[id] = metricsOf(sessions.get(id));
    return {
      ok: true,
      generatedAt: new Date().toISOString(),
      sessionCount: sessions.size,
      sessions: list,
      aggregate: aggregate(),
    };
  }

  function readBody(req, cb) {
    let size = 0;
    const chunks = [];
    let aborted = false;
    req.on('data', (c) => {
      size += c.length;
      if (size > MAX_BODY) { aborted = true; req.destroy(); return; }
      chunks.push(c);
    });
    req.on('end', () => { if (!aborted) cb(null, Buffer.concat(chunks).toString('utf8')); });
    req.on('error', (e) => { if (!aborted) cb(e); });
  }

  function handleReport(req, res, body) {
    let payload;
    try { payload = JSON.parse(body || '{}'); } catch { return sendJson(res, 400, { ok: false, error: 'invalid json' }); }

    const items = [];
    if (Array.isArray(payload)) {
      items.push(...payload);
    } else if (Array.isArray(payload.samples)) {
      for (const s of payload.samples) items.push(Object.assign({ sessionId: payload.sessionId }, s));
    } else if (payload.sample && typeof payload.sample === 'object') {
      items.push(Object.assign({ sessionId: payload.sessionId }, payload.sample));
    } else {
      items.push(payload);
    }

    let last = null;
    for (const it of items) {
      const m = ingest(it);
      if (m) last = m;
    }
    if (!last) return sendJson(res, 400, { ok: false, error: 'no valid sample' });
    return sendJson(res, 200, { ok: true, accepted: items.length, metrics: last });
  }

  function sendJson(res, code, obj) {
    const buf = Buffer.from(JSON.stringify(obj), 'utf8');
    res.writeHead(code, { 'Content-Type': 'application/json; charset=utf-8', 'Content-Length': buf.length });
    res.end(buf);
  }

  function sendDashboard(res) {
    fs.readFile(DASHBOARD, (err, data) => {
      if (err) {
        res.writeHead(500, { 'Content-Type': 'text/plain; charset=utf-8' });
        res.end('dashboard not found');
        return;
      }
      res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Content-Length': data.length });
      res.end(data);
    });
  }

  const server = http.createServer((req, res) => {
    const url = (req.url || '/').split('?')[0];
    if (req.method === 'POST' && url === '/report') {
      readBody(req, (err, body) => {
        if (err) return sendJson(res, 400, { ok: false, error: 'read error' });
        handleReport(req, res, body);
      });
      return;
    }
    if (req.method === 'GET' && url === '/metrics') return sendJson(res, 200, snapshot());
    if (req.method === 'GET' && (url === '/' || url === '/index.html')) return sendDashboard(res);
    if (req.method === 'GET' && url === '/health') return sendJson(res, 200, { ok: true });
    sendJson(res, 404, { ok: false, error: 'not found' });
  });

  return {
    server,
    ingest,
    snapshot,
    // 支持 port=0：由 OS 分配随机端口，并通过回调把真实端口回传给调用方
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

// 便捷入口：启动并打印 QOE_READY 与真实端口
function startQoeServer(port, cb) {
  const qoe = createQoeServer();
  qoe.listen(port, (actualPort) => {
    console.log(`QOE_READY http://127.0.0.1:${actualPort}`);
    if (cb) cb(actualPort);
  });
  return qoe;
}

module.exports = { createQoeServer, startQoeServer, estimateMos };

if (require.main === module) {
  const port = Number(process.argv[2] || process.env.PORT || 8622);
  startQoeServer(port, () => {});
}
