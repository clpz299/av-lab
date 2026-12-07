'use strict';
/*
 * multi_server.js —— 零依赖 N 方多人通话：信令 + SFU 转发 + 弱网(simulcast 层)策略
 *
 * 为什么需要 SFU？
 *   1v1 时两个 peer 点对点直连（Mesh）即可；但 N 方若两两直连，发送端要编码/上传
 *   N-1 路，上行带宽随人数线性爆炸。SFU（Selective Forwarding Unit）让每个 peer
 *   只上传 1 路，由服务器按订阅关系转发，是多人会议的主流方案。
 *
 * 本文件不依赖任何 npm 包（Node 内置 http + crypto 手写 RFC6455 帧），媒体用 JSON
 * 消息模拟——服务端只做「路由 + 层选择」，不解析真实 RTP。
 *
 * 协议（客户端 -> 服务端，JSON 文本帧）：
 *   join       {room, peerId, platform}   platform 如 browser/miniprogram/android，用于演示多端互通
 *   leave      {}                          主动离开房间
 *   publish    {trackId, kind, layers?}   layers 如 ["fhd","hd","sd"]（simulcast 三层）
 *   subscribe  {trackId}                   订阅某条轨道
 *   media      {trackId, payload}          发布者投递一帧，服务端转发给订阅者
 *   report-net {peerId, bitrateKbps}       上报带宽，触发 simulcast 层选择
 *
 * 协议（服务端 -> 客户端）：
 *   joined     {room, peerId, platform}
 *   roster     {room, peers:[{peerId,platform}, ...]}  房间成员表（join/leave 时广播）
 *   published  {trackId, layers}
 *   track      {action, trackId, publisher, kind, layers}
 *   subscribed {trackId}
 *   media      {trackId, seq, layer, payload}  转发给订阅者（发布者自身不收回声）
 *   layer      {peerId, trackId, layer, bitrateKbps}  弱网层选择（广播）
 *   net-reported {peerId, bitrateKbps, tracks}
 *   error      {reason, ...}
 *
 * 用法：
 *   node multi_server.js [port]      # port=0 时由 OS 分配
 *   或作为模块： const { startMultiServer } = require('./multi_server.js');
 *               startMultiServer(0, (err, port) => { ... });
 */
const http = require('http');
const crypto = require('crypto');

const WS_GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';

// simulcast 层等级：fhd(3) > hd(2) > sd(1)
const LAYER_RANK = { fhd: 3, hd: 2, sd: 1 };

// 层选择阈值（kbps）：>=2000 -> fhd；>=800 -> hd；否则 sd
const LAYER_FHD_MIN = 2000;
const LAYER_HD_MIN = 800;

// ---------- WebSocket 基础：握手 / 帧编解码 ----------

function acceptKey(key) {
  return crypto.createHash('sha1').update(key + WS_GUID).digest('base64');
}

// 服务端 -> 客户端：服务端发出的帧不加掩码
function encodeFrame(payload, opcode = 0x1) {
  const data = Buffer.isBuffer(payload) ? payload : Buffer.from(String(payload), 'utf8');
  const len = data.length;
  let header;
  if (len < 126) {
    header = Buffer.from([0x80 | opcode, len]);
  } else if (len < 65536) {
    header = Buffer.alloc(4);
    header[0] = 0x80 | opcode;
    header[1] = 126;
    header.writeUInt16BE(len, 2);
  } else {
    header = Buffer.alloc(10);
    header[0] = 0x80 | opcode;
    header[1] = 127;
    header.writeBigUInt64BE(BigInt(len), 2);
  }
  return Buffer.concat([header, data]);
}

// 客户端 -> 服务端：客户端帧带掩码，按 4 字节循环异或解出明文
function createParser(onMessage) {
  let buf = Buffer.alloc(0);
  let fragments = [];
  return (chunk) => {
    buf = Buffer.concat([buf, chunk]);
    for (;;) {
      if (buf.length < 2) return;
      const fin = (buf[0] & 0x80) !== 0;
      const opcode = buf[0] & 0x0f;
      const masked = (buf[1] & 0x80) !== 0;
      let len = buf[1] & 0x7f;
      let off = 2;
      if (len === 126) {
        if (buf.length < 4) return;
        len = buf.readUInt16BE(2);
        off = 4;
      } else if (len === 127) {
        if (buf.length < 10) return;
        len = Number(buf.readBigUInt64BE(2));
        off = 10;
      }
      let mask = null;
      if (masked) {
        if (buf.length < off + 4) return;
        mask = buf.slice(off, off + 4);
        off += 4;
      }
      if (buf.length < off + len) return;
      const payload = Buffer.from(buf.slice(off, off + len));
      if (mask) for (let i = 0; i < payload.length; i++) payload[i] ^= mask[i % 4];
      buf = buf.slice(off + len);

      if (opcode === 0x8) { onMessage({ op: 'close' }); return; }
      if (opcode === 0x9) { onMessage({ op: 'ping', payload }); continue; }
      if (opcode === 0xa) { continue; } // pong
      if (opcode === 0x0) {
        fragments.push(payload);
        if (fin) { onMessage({ op: 'text', payload: Buffer.concat(fragments) }); fragments = []; }
        continue;
      }
      if (!fin) { fragments = [payload]; continue; }
      onMessage({ op: 'text', payload });
    }
  };
}

// ---------- 弱网策略：按上报带宽选 simulcast 层（确定性、可断言）----------

// 在「可用层」里挑 rank <= 目标 rank 的最高层；若都不满足则退到最低可用层。
function pickLayer(bitrateKbps, layers) {
  const avail = (Array.isArray(layers) && layers.length) ? layers.slice() : ['fhd', 'hd', 'sd'];
  const kb = Number(bitrateKbps) || 0;
  const desired = kb >= LAYER_FHD_MIN ? 3 : (kb >= LAYER_HD_MIN ? 2 : 1);
  let best = null;
  for (const l of avail) {
    const r = LAYER_RANK[l] || 0;
    if (r <= desired && (best === null || r > (LAYER_RANK[best] || 0))) best = l;
  }
  if (best === null) {
    best = avail[0];
    for (const l of avail) if ((LAYER_RANK[l] || 0) < (LAYER_RANK[best] || 0)) best = l;
  }
  return best;
}

// ---------- 多人 SFU 服务端 ----------

function startMultiServer(port, cb) {
  const rooms = new Map(); // roomName -> { name, peers:Map<peerId,peer>, tracks:Map<trackId,track>, subs:Map<trackId,Set<peerId>> }

  const httpServer = http.createServer((req, res) => {
    res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
    res.end('L3-06 multi_server: 请使用 WebSocket 连接');
  });

  function getRoom(name) {
    let r = rooms.get(name);
    if (!r) {
      r = { name, peers: new Map(), tracks: new Map(), subs: new Map() };
      rooms.set(name, r);
    }
    return r;
  }

  function rosterOf(room) {
    return [...room.peers.values()].map((p) => ({ peerId: p.peerId, platform: p.platform }));
  }

  function broadcast(room, obj) {
    const frame = encodeFrame(JSON.stringify(obj));
    for (const p of room.peers.values()) {
      if (!p.socket.destroyed) p.socket.write(frame);
    }
  }

  function roomOf(peer) {
    return peer.room ? rooms.get(peer.room) : null;
  }

  // 断线/离开清理：移除 peer、其订阅、其发布的轨道，并广播 roster
  function cleanup(peer) {
    if (peer.cleaned) return;
    peer.cleaned = true;
    const room = roomOf(peer);
    if (room) {
      room.peers.delete(peer.peerId);
      for (const set of room.subs.values()) set.delete(peer.peerId);
      for (const [tid, t] of [...room.tracks]) {
        if (t.publisher === peer.peerId) {
          room.tracks.delete(tid);
          room.subs.delete(tid);
        }
      }
      if (room.peers.size === 0) {
        rooms.delete(room.name);
      } else {
        broadcast(room, { type: 'roster', room: room.name, peers: rosterOf(room) });
      }
    }
    if (peer.socket && !peer.socket.destroyed) peer.socket.destroy();
    peer.room = null;
  }

  function handle(peer, msg, send) {
    if (msg.type === 'join') {
      if (typeof msg.room !== 'string' || !msg.room.trim()) { send({ type: 'error', reason: 'empty room' }); return; }
      if (typeof msg.peerId !== 'string' || !msg.peerId.trim()) { send({ type: 'error', reason: 'empty peerId' }); return; }
      const room = getRoom(msg.room);
      peer.peerId = msg.peerId;
      peer.platform = msg.platform || 'unknown';
      peer.room = msg.room;
      room.peers.set(peer.peerId, peer);
      send({ type: 'joined', room: room.name, peerId: peer.peerId, platform: peer.platform });
      broadcast(room, { type: 'roster', room: room.name, peers: rosterOf(room) });
      return;
    }

    if (msg.type === 'leave') { cleanup(peer); return; }

    const room = roomOf(peer);
    if (!room) { send({ type: 'error', reason: 'not in room' }); return; }

    if (msg.type === 'publish') {
      const layers = (Array.isArray(msg.layers) && msg.layers.length) ? msg.layers.slice() : ['fhd', 'hd', 'sd'];
      const track = {
        trackId: msg.trackId,
        publisher: peer.peerId,
        kind: msg.kind || 'video',
        layers,
        seq: 0,
      };
      room.tracks.set(track.trackId, track);
      if (!room.subs.has(track.trackId)) room.subs.set(track.trackId, new Set());
      send({ type: 'published', trackId: track.trackId, layers: track.layers });
      broadcast(room, {
        type: 'track', action: 'add', trackId: track.trackId,
        publisher: track.publisher, kind: track.kind, layers: track.layers,
      });
      return;
    }

    if (msg.type === 'subscribe') {
      const track = room.tracks.get(msg.trackId);
      if (!track) { send({ type: 'error', reason: 'no such track', trackId: msg.trackId }); return; }
      if (track.publisher === peer.peerId) { send({ type: 'error', reason: 'cannot subscribe own track' }); return; }
      let set = room.subs.get(msg.trackId);
      if (!set) { set = new Set(); room.subs.set(msg.trackId, set); }
      set.add(peer.peerId);
      send({ type: 'subscribed', trackId: msg.trackId });
      return;
    }

    if (msg.type === 'media') {
      const track = room.tracks.get(msg.trackId);
      if (!track) { send({ type: 'error', reason: 'no such track', trackId: msg.trackId }); return; }
      if (track.publisher !== peer.peerId) { send({ type: 'error', reason: 'not the publisher' }); return; }
      const seq = ++track.seq;
      const set = room.subs.get(msg.trackId) || new Set();
      for (const pid of set) {
        if (pid === track.publisher) continue; // 发布者自身不收回声
        const sub = room.peers.get(pid);
        if (!sub || sub.socket.destroyed) continue;
        const layer = sub.layerByTrack.get(msg.trackId) || track.layers[0];
        sub.socket.write(encodeFrame(JSON.stringify({
          type: 'media', trackId: msg.trackId, seq, layer, payload: msg.payload,
        })));
      }
      return;
    }

    if (msg.type === 'report-net') {
      const targetId = msg.peerId || peer.peerId;
      const target = room.peers.get(targetId);
      if (!target) { send({ type: 'error', reason: 'no such peer', peerId: targetId }); return; }
      let count = 0;
      for (const [tid, set] of room.subs) {
        if (!set.has(targetId)) continue;
        const track = room.tracks.get(tid);
        if (!track) continue;
        const layer = pickLayer(msg.bitrateKbps, track.layers);
        target.layerByTrack.set(tid, layer);
        broadcast(room, { type: 'layer', peerId: targetId, trackId: tid, layer, bitrateKbps: msg.bitrateKbps });
        count++;
      }
      send({ type: 'net-reported', peerId: targetId, bitrateKbps: msg.bitrateKbps, tracks: count });
      return;
    }

    send({ type: 'error', reason: 'unknown type', got: msg.type });
  }

  httpServer.on('upgrade', (req, socket) => {
    const key = req.headers['sec-websocket-key'];
    if (!key) { socket.destroy(); return; }
    socket.write(
      'HTTP/1.1 101 Switching Protocols\r\n' +
      'Upgrade: websocket\r\n' +
      'Connection: Upgrade\r\n' +
      `Sec-WebSocket-Accept: ${acceptKey(key)}\r\n\r\n`
    );

    const peer = { peerId: null, platform: null, room: null, socket, cleaned: false, layerByTrack: new Map() };
    const send = (obj) => { if (!socket.destroyed) socket.write(encodeFrame(JSON.stringify(obj))); };

    const parse = createParser((m) => {
      if (m.op === 'close') { cleanup(peer); return; }
      if (m.op === 'ping') { socket.write(encodeFrame(m.payload, 0xa)); return; }
      if (m.op !== 'text') return;
      let msg;
      try { msg = JSON.parse(m.payload.toString('utf8')); } catch { return; }
      handle(peer, msg, send);
    });

    socket.on('data', parse);
    socket.on('close', () => cleanup(peer));
    socket.on('error', () => cleanup(peer));
  });

  const listenPort = Number(port) || 0;
  httpServer.listen(listenPort, '127.0.0.1', () => {
    if (cb) cb(null, httpServer.address().port);
  });
  return httpServer;
}

if (require.main === module) {
  const port = Number(process.argv[2] || process.env.PORT || 8620);
  startMultiServer(port, (err, actual) => {
    if (err) { console.error('MULTI_ERROR', err.message); process.exit(1); }
    console.log(`MULTI_READY ws://127.0.0.1:${actual}`);
  });
}

module.exports = { startMultiServer, pickLayer, LAYER_RANK };
