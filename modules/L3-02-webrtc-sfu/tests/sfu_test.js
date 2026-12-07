'use strict';
/*
 * sfu_test.js —— L3-02 SFU 信令 + 媒体转发协议级测试（零第三方依赖）
 *
 * 在「同一进程」内 startSfuServer(0, ...) 启动服务（port=0，由 OS 分配随机端口，
 * 避免端口冲突），再用 Node 内置全局 WebSocket 建 3 个客户端，覆盖：
 *   1) 三端 join 同一房间 -> 各自收到 roster(peers=3)；
 *   2) A 发布 v1，B/C 订阅 v1 -> roster 反映发布与订阅关系；
 *   3) A 发媒体包 -> B、C 收到 SFU 转发，A 不回环收到自己的包；
 *   4) C 离开 -> A、B 收到更新 roster(peers=2)。
 *
 * 退出码：0 全部通过（打印 sfu_practice PASS）；1 有失败。
 */
const { startSfuServer } = require('../server/sfu_server');

const checks = [];
const record = (name, ok, detail = '') => {
  checks.push({ name, ok, detail });
  console.log(`${ok ? '[ok]  ' : '[FAIL]'} ${name}${detail ? '  -- ' + detail : ''}`);
};
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// 极简 WebSocket 测试客户端：维护收件箱 + 按谓词等待某条消息
function mkClient(url) {
  const ws = new WebSocket(url);
  const inbox = [];
  let waiter = null;
  const flush = () => {
    if (!waiter) return;
    const i = inbox.findIndex(waiter.pred);
    if (i >= 0) { const m = inbox.splice(i, 1)[0]; const w = waiter; waiter = null; w.resolve(m); }
  };
  ws.onmessage = (ev) => { inbox.push(JSON.parse(ev.data)); flush(); };
  return {
    ws,
    inbox,
    open: new Promise((res, rej) => { ws.onopen = () => res(); ws.onerror = () => rej(new Error('ws error')); }),
    send: (o) => ws.send(JSON.stringify(o)),
    wait(pred, ms = 5000) {
      return new Promise((resolve, reject) => {
        waiter = { pred, resolve };
        flush();
        setTimeout(() => { if (waiter) { waiter = null; reject(new Error('timeout waiting message')); } }, ms);
      });
    },
    close: () => ws.close(),
  };
}

const rosterWithPeers = (n) => (m) => m.type === 'roster' && Array.isArray(m.peers) && m.peers.length === n;
const isMedia = (seq) => (m) => m.type === 'media' && m.trackId === 'v1' && m.seq === seq;

(async () => {
  let sfu;
  let port;
  await new Promise((resolve) => {
    sfu = startSfuServer(0, (p) => { port = p; resolve(); });
  });

  const url = `ws://127.0.0.1:${port}`;
  const A = mkClient(url);
  const B = mkClient(url);
  const C = mkClient(url);

  try {
    await Promise.all([A.open, B.open, C.open]);

    // 1) 三端加入同一房间，各自收到 roster(peers=3)
    A.send({ type: 'join', room: 'r1', peerId: 'A' });
    B.send({ type: 'join', room: 'r1', peerId: 'B' });
    C.send({ type: 'join', room: 'r1', peerId: 'C' });
    const rA = await A.wait(rosterWithPeers(3));
    const rB = await B.wait(rosterWithPeers(3));
    const rC = await C.wait(rosterWithPeers(3));
    record('三端 join 后各收到 roster(peers=3)',
      rA.peers.length === 3 && rB.peers.length === 3 && rC.peers.length === 3,
      `A=${rA.peers.length} B=${rB.peers.length} C=${rC.peers.length}`);

    // 2) A 发布 v1；B、C 订阅 v1
    A.send({ type: 'publish', trackId: 'v1', kind: 'video' });
    await A.wait((m) => m.type === 'roster' && m.tracks.some((t) => t.trackId === 'v1'));
    record('A 发布 v1 后 roster 含该轨道', true, 'trackId=v1 kind=video');

    B.send({ type: 'subscribe', trackId: 'v1' });
    C.send({ type: 'subscribe', trackId: 'v1' });
    const subB = await B.wait((m) => m.type === 'roster'
      && m.tracks.some((t) => t.trackId === 'v1' && t.subscribers.includes('B')));
    const subC = await C.wait((m) => m.type === 'roster'
      && m.tracks.some((t) => t.trackId === 'v1' && t.subscribers.includes('C')));
    record('B/C 订阅 v1 成功(roster.subscribers 含各自)', !!subB && !!subC);

    // 3) A 发送媒体包 -> B、C 收到转发，A 不应收到自己的转发
    for (let seq = 1; seq <= 3; seq++) A.send({ type: 'media', trackId: 'v1', seq, payload: 'p' + seq });
    const b1 = await B.wait(isMedia(1));
    const b2 = await B.wait(isMedia(2));
    const b3 = await B.wait(isMedia(3));
    const c1 = await C.wait(isMedia(1));
    const c2 = await C.wait(isMedia(2));
    const c3 = await C.wait(isMedia(3));
    record('SFU 将 A 的媒体包转发给订阅者 B',
      b1.payload === 'p1' && b2.payload === 'p2' && b3.payload === 'p3',
      `seq=${[b1.seq, b2.seq, b3.seq].join(',')} publisher=${b1.publisher}`);
    record('SFU 将 A 的媒体包转发给订阅者 C',
      c1.payload === 'p1' && c2.payload === 'p2' && c3.payload === 'p3',
      `seq=${[c1.seq, c2.seq, c3.seq].join(',')}`);

    await sleep(200);
    const aMedia = A.inbox.filter((m) => m.type === 'media').length;
    record('发布者 A 不收到自己发布的转发(SFU 不回环)', aMedia === 0, `A.media=${aMedia}`);

    // 4) C 离开 -> A、B 收到 roster(peers=2)
    C.send({ type: 'leave' });
    const rA2 = await A.wait(rosterWithPeers(2));
    const rB2 = await B.wait(rosterWithPeers(2));
    record('C 离开后 A/B 收到更新 roster(peers=2)',
      rA2.peers.length === 2 && rB2.peers.length === 2,
      `A=[${rA2.peers.join(',')}] B=[${rB2.peers.join(',')}]`);
  } catch (e) {
    record('未捕获异常', false, e.message);
  } finally {
    A.close(); B.close(); C.close();
    await new Promise((res) => sfu.close(res));
  }

  const ok = checks.every((c) => c.ok);
  console.log(ok ? 'sfu_practice PASS' : 'sfu_practice FAIL');
  process.exit(ok ? 0 : 1);
})();
