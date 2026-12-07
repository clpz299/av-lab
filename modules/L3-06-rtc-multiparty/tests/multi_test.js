'use strict';
/*
 * multi_test.js —— L3-06 多人实时通话系统（多端互通）进程内测试
 *
 * 进程内直接 startMultiServer(0,...)（port=0 由 OS 分配，避免端口冲突），
 * 用 Node 内置 WebSocket 客户端冒充 4 个终端（browser/miniprogram/android/browser），
 * 覆盖：多人 join + roster、SFU 转发（发布者不收回声）、弱网 simulcast 层选择、
 * 断线 roster 广播。
 *
 * 输出末行：multi_practice PASS / FAIL
 * 退出码：0 全部通过；1 有失败
 */
const path = require('path');
const { startMultiServer } = require(path.join(__dirname, '..', 'server', 'multi_server.js'));

const checks = [];
const record = (name, ok, detail = '') => {
  checks.push({ name, ok, detail });
  console.log(`${ok ? '[ok]  ' : '[FAIL]'} ${name}${detail ? '  -- ' + detail : ''}`);
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// 轮询断言：等待某个条件成立
async function waitFor(fn, ms = 4000, step = 10) {
  const t0 = Date.now();
  for (;;) {
    if (fn()) return true;
    if (Date.now() - t0 > ms) return false;
    await sleep(step);
  }
}

function mkClient(url) {
  const ws = new WebSocket(url);
  const inbox = [];
  ws.onmessage = (ev) => { try { inbox.push(JSON.parse(ev.data)); } catch { /* ignore */ } };
  return {
    ws,
    inbox,
    open: new Promise((res, rej) => { ws.onopen = () => res(); ws.onerror = () => rej(new Error('ws error')); }),
    send: (o) => ws.send(JSON.stringify(o)),
    close: () => ws.close(),
    count: (pred) => inbox.filter(pred).length,
  };
}

(async () => {
  const srv = startMultiServer(0, () => {});
  for (let i = 0; i < 100 && !srv.address(); i++) await sleep(20);
  if (!srv.address()) { console.log('无法启动多人服务端'); process.exit(1); }
  const PORT = srv.address().port;
  const URL = `ws://127.0.0.1:${PORT}`;

  try {
    // ---------- 1) 4 端 join 同一房间，roster 含 4 个 peer 及各自 platform ----------
    const A = mkClient(URL); await A.open;
    A.send({ type: 'join', room: 'room1', peerId: 'A', platform: 'browser' });
    const B = mkClient(URL); await B.open;
    B.send({ type: 'join', room: 'room1', peerId: 'B', platform: 'miniprogram' });
    const C = mkClient(URL); await C.open;
    C.send({ type: 'join', room: 'room1', peerId: 'C', platform: 'android' });
    const D = mkClient(URL); await D.open;
    D.send({ type: 'join', room: 'room1', peerId: 'D', platform: 'browser' });

    const gotRoster4 = await waitFor(() => A.inbox.some((m) => m.type === 'roster' && m.peers.length === 4));
    record('4 端 join 同一房间，roster 含 4 个 peer', gotRoster4);
    const roster4 = A.inbox.filter((m) => m.type === 'roster' && m.peers.length === 4).pop();
    const pmap = roster4 ? Object.fromEntries(roster4.peers.map((p) => [p.peerId, p.platform])) : {};
    record(
      'roster 含各端 platform',
      pmap.A === 'browser' && pmap.B === 'miniprogram' && pmap.C === 'android' && pmap.D === 'browser',
      JSON.stringify(pmap)
    );

    // ---------- 2) A 发布 v1（3 层），B/C/D 订阅；A 发 media，B/C/D 收到、A 不收到 ----------
    A.send({ type: 'publish', trackId: 'v1', kind: 'video', layers: ['fhd', 'hd', 'sd'] });
    const pubOk = await waitFor(() => A.inbox.some((m) => m.type === 'published' && m.trackId === 'v1'));
    record('A 发布 v1（带 fhd/hd/sd 三层）', pubOk);

    B.send({ type: 'subscribe', trackId: 'v1' });
    C.send({ type: 'subscribe', trackId: 'v1' });
    D.send({ type: 'subscribe', trackId: 'v1' });
    const subOk =
      (await waitFor(() => B.inbox.some((m) => m.type === 'subscribed' && m.trackId === 'v1'))) &&
      (await waitFor(() => C.inbox.some((m) => m.type === 'subscribed' && m.trackId === 'v1'))) &&
      (await waitFor(() => D.inbox.some((m) => m.type === 'subscribed' && m.trackId === 'v1')));
    record('B/C/D 均订阅 v1 成功', subOk);

    const N = 3;
    for (let i = 1; i <= N; i++) A.send({ type: 'media', trackId: 'v1', payload: 'frame-' + i });
    const isMedia = (m) => m.type === 'media' && m.trackId === 'v1';
    const gotB = await waitFor(() => B.count(isMedia) >= N);
    const gotC = await waitFor(() => C.count(isMedia) >= N);
    const gotD = await waitFor(() => D.count(isMedia) >= N);
    record('B/C/D 收到 A 转发的 media', gotB && gotC && gotD,
      `B=${B.count(isMedia)} C=${C.count(isMedia)} D=${D.count(isMedia)}`);

    const bSeqs = B.inbox.filter(isMedia).map((m) => m.seq);
    record('转发 seq 递增（服务端按轨道自增）', JSON.stringify(bSeqs) === JSON.stringify([1, 2, 3]),
      `seqs=${JSON.stringify(bSeqs)}`);

    await sleep(200);
    const aMedia = A.count((m) => m.type === 'media');
    record('发布者 A 不收到自己的媒体回声', aMedia === 0, `A.media=${aMedia}`);

    // ---------- 3) 弱网 simulcast 层选择 ----------
    B.send({ type: 'report-net', peerId: 'B', bitrateKbps: 500 });
    const bSd = await waitFor(() => B.inbox.some((m) => m.type === 'layer' && m.peerId === 'B' && m.trackId === 'v1' && m.layer === 'sd'));
    record('B 上报 500kbps -> 选择 sd 层', bSd);

    C.send({ type: 'report-net', peerId: 'C', bitrateKbps: 3000 });
    const cFhd = await waitFor(() => C.inbox.some((m) => m.type === 'layer' && m.peerId === 'C' && m.trackId === 'v1' && m.layer === 'fhd'));
    record('C 上报 3000kbps -> 选择 fhd 层', cFhd);

    // 层选择后，转发给 B 的 media 应带上所选层 sd
    A.send({ type: 'media', trackId: 'v1', payload: 'after-net' });
    const bLayerOnMedia = await waitFor(() => B.inbox.some((m) => isMedia(m) && m.payload === 'after-net' && m.layer === 'sd'));
    record('弱网后转发给 B 的 media 带所选层(sd)', bLayerOnMedia);

    // ---------- 4) D leave，其余 peer 收到 roster(3) ----------
    D.send({ type: 'leave' });
    const gotRoster3 = await waitFor(() => A.inbox.some((m) => m.type === 'roster' && m.peers.length === 3));
    record('D leave 后其余 peer 收到 roster(3 个)', gotRoster3);
    const roster3 = A.inbox.filter((m) => m.type === 'roster' && m.peers.length === 3).pop();
    record('roster(3) 不再包含 D', !!roster3 && !roster3.peers.some((p) => p.peerId === 'D'),
      roster3 ? JSON.stringify(roster3.peers.map((p) => p.peerId)) : 'none');

    A.close(); B.close(); C.close();
  } catch (e) {
    record('未捕获异常', false, e.message);
  } finally {
    srv.close();
  }

  const ok = checks.every((c) => c.ok);
  if (ok) {
    console.log('multi_practice PASS');
    process.exit(0);
  } else {
    const failed = checks.filter((c) => !c.ok).map((c) => c.name);
    console.log('multi_practice FAIL: ' + failed.join('; '));
    process.exit(1);
  }
})();
