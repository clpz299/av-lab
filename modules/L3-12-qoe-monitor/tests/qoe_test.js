'use strict';
/*
 * qoe_test.js —— L3-12 QoE 监控服务质量级测试（零第三方依赖）
 *
 * 在「同一进程」内 startQoeServer(0, ...) 启动服务（port=0，由 OS 分配随机端口，
 * 避免端口冲突），用 Node 内置 http 发起请求，构造两段上报序列：
 *   1) normal：正常网络（640kbps、零丢包、5ms 抖动、帧率稳定）;
 *   2) weak  ：弱网（320kbps、5% 丢包、30ms 抖动、出现 2 次冻结卡顿）;
 * 然后 GET /metrics 断言 avgBitrate / lossRate / stallCount / MOS 落在预期区间，
 * 最后 GET / 断言返回 200 且 HTML 含关键元素。
 *
 * 退出码：0 全部通过（打印 qoe_practice PASS）；1 有失败。
 */
const http = require('http');
const { startQoeServer } = require('../server/qoe_server');

const checks = [];
const record = (name, ok, detail = '') => {
  checks.push({ name, ok, detail });
  console.log(`${ok ? '[ok]  ' : '[FAIL]'} ${name}${detail ? '  -- ' + detail : ''}`);
};

function request(port, method, urlPath, body) {
  return new Promise((resolve, reject) => {
    const payload = body == null ? null : Buffer.from(JSON.stringify(body), 'utf8');
    const req = http.request(
      { host: '127.0.0.1', port, method, path: urlPath,
        headers: payload ? { 'Content-Type': 'application/json', 'Content-Length': payload.length } : {} },
      (res) => {
        const chunks = [];
        res.on('data', (c) => chunks.push(c));
        res.on('end', () => resolve({
          status: res.statusCode,
          contentType: res.headers['content-type'] || '',
          text: Buffer.concat(chunks).toString('utf8'),
        }));
      }
    );
    req.on('error', reject);
    if (payload) req.write(payload);
    req.end();
  });
}

// 构造 normal（正常网络）样本序列：11 个采样点，间隔 1s
function normalSamples() {
  const out = [];
  for (let i = 0; i <= 10; i++) {
    out.push({
      sessionId: 'normal',
      timestamp: i * 1000,
      bytesReceived: i * 80000,       // 每区间 80000 字节 => 640 kbps
      packetsReceived: i * 100,       // 每区间 100 包
      packetsLost: 0,                 // 零丢包
      jitter: 5,                      // 5ms
      framesDecoded: i * 30,          // 稳定 30fps
      framesDropped: 0,
      firstFrameMs: 220,
    });
  }
  return out;
}

// 构造 weak（弱网丢包/卡顿）样本序列：11 个采样点，间隔 1s，5% 丢包 + 2 次冻结
function weakSamples() {
  const frames = [0, 30, 60, 90, 120, 120, 150, 180, 180, 210, 240]; // i=5、i=8 处冻结
  const out = [];
  for (let i = 0; i <= 10; i++) {
    out.push({
      sessionId: 'weak',
      timestamp: i * 1000,
      bytesReceived: i * 40000,       // 每区间 40000 字节 => 320 kbps
      packetsReceived: i * 95,        // 每区间收 95 包
      packetsLost: i * 5,             // 每区间丢 5 包 => 5%
      jitter: 30,                     // 30ms
      framesDecoded: frames[i],       // 出现 2 次不推进 = 冻结
      framesDropped: 0,
      firstFrameMs: 1500,
    });
  }
  return out;
}

function inRange(v, lo, hi) { return typeof v === 'number' && v >= lo && v <= hi; }

(async () => {
  let qoe;
  let port;
  await new Promise((resolve) => { qoe = startQoeServer(0, (p) => { port = p; resolve(); }); });

  try {
    // 1) 上报 normal 会话
    for (const s of normalSamples()) {
      const r = await request(port, 'POST', '/report', s);
      if (r.status !== 200) throw new Error(`normal report 返回 ${r.status}`);
    }
    // 2) 上报 weak 会话（整段一次提交，验证批量样本）
    const wr = await request(port, 'POST', '/report', { sessionId: 'weak', samples: weakSamples().map((s) => {
      const { sessionId, ...rest } = s; return rest;
    }) });
    if (wr.status !== 200) throw new Error(`weak report 返回 ${wr.status}`);

    // 3) 拉取聚合指标
    const mr = await request(port, 'GET', '/metrics');
    if (mr.status !== 200) throw new Error(`GET /metrics 返回 ${mr.status}`);
    const metrics = JSON.parse(mr.text);
    const n = metrics.sessions.normal;
    const w = metrics.sessions.weak;
    if (!n || !w) throw new Error('缺少 normal/weak 会话指标');

    console.log(`Session normal: AvgBitrateKbps=${n.avgBitrateKbps} LossRate=${n.lossRate} StallCount=${n.stallCount} StallRatio=${n.stallRatio} Jitter=${n.avgJitterMs} Mos=${n.mos}`);
    console.log(`Session weak:   AvgBitrateKbps=${w.avgBitrateKbps} LossRate=${w.lossRate} StallCount=${w.stallCount} StallRatio=${w.stallRatio} Jitter=${w.avgJitterMs} Mos=${w.mos}`);

    record('normal 平均码率约 640 kbps', inRange(n.avgBitrateKbps, 600, 680), `avgBitrateKbps=${n.avgBitrateKbps}`);
    record('normal 丢包率接近 0%', n.lossRate < 0.5, `lossRate=${n.lossRate}`);
    record('normal 无卡顿(stallCount=0)', n.stallCount === 0, `stallCount=${n.stallCount}`);
    record('normal MOS 优秀(>=4.0)', n.mos >= 4.0, `mos=${n.mos} quality=${n.quality}`);

    record('weak 平均码率约 320 kbps', inRange(w.avgBitrateKbps, 300, 340), `avgBitrateKbps=${w.avgBitrateKbps}`);
    record('weak 丢包率约 5%', inRange(w.lossRate, 4, 6), `lossRate=${w.lossRate}`);
    record('weak 检测到 2 次卡顿冻结', w.stallCount === 2, `stallCount=${w.stallCount} stallRatio=${w.stallRatio}`);
    record('weak MOS 一般(2.0,3.5) 区间', w.mos > 2.0 && w.mos < 3.5, `mos=${w.mos} quality=${w.quality}`);
    record('weak 首帧时间上报正确', w.firstFrameMs === 1500, `firstFrameMs=${w.firstFrameMs}`);

    record('聚合指标含两个会话', metrics.sessionCount === 2 && metrics.aggregate.sessionCount === 2,
      `sessionCount=${metrics.sessionCount}`);

    // 4) 静态看板
    const hr = await request(port, 'GET', '/');
    record('GET / 返回 200', hr.status === 200, `status=${hr.status}`);
    record('GET / 为 HTML', hr.contentType.indexOf('text/html') >= 0, `contentType=${hr.contentType}`);
    const html = hr.text;
    const markers = ['QoE Dashboard', 'id="sessions"', 'id="summary"', "fetch('/metrics'", 'AvgBitrate', 'LossRate', 'StallRatio'];
    const missing = markers.filter((m) => html.indexOf(m) < 0);
    record('看板 HTML 含关键元素且无外部 CDN', missing.length === 0 && html.indexOf('http://cdn') < 0 && html.indexOf('https://cdn') < 0,
      missing.length ? `缺少=${missing.join(',')}` : 'markers ok, no CDN');
  } catch (e) {
    record('未捕获异常', false, e.message);
  } finally {
    await new Promise((res) => qoe.close(res));
  }

  const ok = checks.every((c) => c.ok);
  console.log(ok ? 'qoe_practice PASS' : 'qoe_practice FAIL');
  process.exit(ok ? 0 : 1);
})();
