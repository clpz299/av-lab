'use strict';
/*
 * sfu_server.js —— 零依赖的 WebRTC 信令服务器 + SFU-lite 媒体路由
 *
 * 为什么需要 SFU？
 *   1v1 通话里媒体是 P2P 直连的，信令服务器只搬 SDP/ICE，不碰媒体。
 *   但多人会议下若人人互连（Mesh），每端上行要乘以人数，很快撑爆带宽。
 *   SFU（Selective Forwarding Unit，选择性转发单元）的思路是：
 *   每个端只上行「一份」自己的码流给服务器，服务器再按「谁订阅了谁」把它转发出去。
 *   这样每端上行恒定为 1 路，转发的工作交给服务器（下行仍随订阅数增长）。
 *
 * 本实现：
 *   - WebSocket 服务端：Node 内置 http + crypto 手写 RFC6455 帧，零第三方依赖；
 *   - 信令 + SFU 逻辑：房间管理(room->peer->track)、发布(publish)/订阅(subscribe)、
 *     媒体转发(media) 全部走同一条 WebSocket 连接；
 *   - 真实媒体用 JSON 消息 media{trackId,seq,payload} 模拟二进制 RTP 包。
 *
 * 消息协议（客户端 -> 服务端，JSON，字段 type）：
 *   join      {room, peerId}          加入房间（可重复调用，先自动退出旧房间）
 *   leave     {}                      离开房间
 *   publish   {trackId, kind}         发布一条轨道（kind 形如 video/audio）
 *   subscribe {trackId}               订阅某条轨道
 *   unpublish {trackId}               取消发布（仅发布者可调用）
 *   media     {trackId, seq, payload} 媒体包（仅转发给该轨道的订阅者，不回环给发布者）
 *
 * 服务端 -> 客户端：
 *   joined    {room, peerId}
 *   roster    {room, peers:[peerId...], tracks:[{trackId,kind,publisher,subscribers:[...]}]}
 *   subscribed{trackId}
 *   media     {trackId, publisher, seq, payload}   转发来的媒体包
 *   error     {reason}
 *
 * 用法：
 *   node sfu_server.js [port]        # port 省略时默认 8615；port=0 表示由 OS 分配随机端口
 */
const http = require('http');
const crypto = require('crypto');

const WS_GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';

// ---------- WebSocket 基础：握手 / 帧编解码（参考 L1-13 的实现） ----------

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

// 客户端 -> 服务端：客户端帧必须带掩码，需按 4 字节循环异或还原明文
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

// ---------- SFU 核心：房间 / 发布 / 订阅 / 转发 ----------

function createSfuServer() {
  // room -> { name, peers: Map<peerId, peer>, tracks: Map<trackId, track> }
  const rooms = new Map();

  function getRoom(name) {
    let r = rooms.get(name);
    if (!r) { r = { name, peers: new Map(), tracks: new Map() }; rooms.set(name, r); }
    return r;
  }

  // 组装当前房间名册：谁在线、有哪些轨道、各自被谁订阅
  function rosterOf(room) {
    return {
      type: 'roster',
      room: room.name,
      peers: Array.from(room.peers.keys()),
      tracks: Array.from(room.tracks.values()).map((t) => ({
        trackId: t.trackId,
        kind: t.kind,
        publisher: t.publisher,
        subscribers: Array.from(t.subscribers),
      })),
    };
  }

  function broadcastRoster(room) {
    const msg = rosterOf(room);
    for (const peer of room.peers.values()) peer.send(msg);
  }

  // 断开/离开的清理：移除 peer、下线它发布的轨道、从别人的订阅列表里摘除，然后广播 roster
  function removePeer(peer, notify) {
    const room = peer.room ? rooms.get(peer.room) : null;
    peer.room = null;
    if (!room) return;
    room.peers.delete(peer.peerId);
    for (const [trackId, t] of room.tracks) {
      if (t.publisher === peer.peerId) room.tracks.delete(trackId);
      else t.subscribers.delete(peer.peerId);
    }
    if (notify) broadcastRoster(room);
    if (room.peers.size === 0 && room.tracks.size === 0) rooms.delete(room.name);
  }

  function handle(peer, msg) {
    const type = msg && msg.type;

    if (type === 'join') {
      const roomName = msg.room;
      const peerId = msg.peerId;
      if (typeof roomName !== 'string' || !roomName.trim()) { peer.send({ type: 'error', reason: 'empty room' }); return; }
      if (typeof peerId !== 'string' || !peerId.trim()) { peer.send({ type: 'error', reason: 'empty peerId' }); return; }
      if (peer.room) removePeer(peer, true); // 重复 join 视为换房：先退旧房
      const room = getRoom(roomName);
      if (room.peers.has(peerId)) { peer.send({ type: 'error', reason: 'peerId taken' }); return; }
      peer.peerId = peerId;
      peer.room = roomName;
      room.peers.set(peerId, peer);
      peer.send({ type: 'joined', room: roomName, peerId });
      broadcastRoster(room);
      return;
    }

    if (type === 'leave') { removePeer(peer, true); return; }

    const room = peer.room ? rooms.get(peer.room) : null;

    if (type === 'publish') {
      if (!room) { peer.send({ type: 'error', reason: 'not in room' }); return; }
      const trackId = msg.trackId;
      if (typeof trackId !== 'string' || !trackId.trim()) { peer.send({ type: 'error', reason: 'empty trackId' }); return; }
      if (room.tracks.has(trackId)) { peer.send({ type: 'error', reason: 'trackId taken' }); return; }
      room.tracks.set(trackId, {
        trackId,
        kind: msg.kind || 'video',
        publisher: peer.peerId,
        subscribers: new Set(),
      });
      broadcastRoster(room);
      return;
    }

    if (type === 'subscribe') {
      if (!room) { peer.send({ type: 'error', reason: 'not in room' }); return; }
      const t = room.tracks.get(msg.trackId);
      if (!t) { peer.send({ type: 'error', reason: 'no such track' }); return; }
      t.subscribers.add(peer.peerId);
      peer.send({ type: 'subscribed', trackId: t.trackId });
      broadcastRoster(room);
      return;
    }

    if (type === 'unpublish') {
      if (!room) { peer.send({ type: 'error', reason: 'not in room' }); return; }
      const t = room.tracks.get(msg.trackId);
      if (t && t.publisher === peer.peerId) {
        room.tracks.delete(msg.trackId);
        broadcastRoster(room);
      }
      return;
    }

    if (type === 'media') {
      if (!room) return;
      const t = room.tracks.get(msg.trackId);
      if (!t) return;
      // SFU 转发：只发给该轨道的订阅者，且不回环给发布者自己
      const out = {
        type: 'media',
        trackId: msg.trackId,
        publisher: t.publisher,
        seq: msg.seq,
        payload: msg.payload,
      };
      for (const subId of t.subscribers) {
        if (subId === peer.peerId) continue;
        const sub = room.peers.get(subId);
        if (sub) sub.send(out);
      }
      return;
    }
  }

  const server = http.createServer((req, res) => {
    res.writeHead(200, { 'Content-Type': 'text/plain; charset=utf-8' });
    res.end('sfu_server: websocket signaling endpoint\n');
  });

  server.on('upgrade', (req, socket) => {
    const key = req.headers['sec-websocket-key'];
    if (!key) { socket.destroy(); return; }
    socket.write(
      'HTTP/1.1 101 Switching Protocols\r\n' +
      'Upgrade: websocket\r\n' +
      'Connection: Upgrade\r\n' +
      `Sec-WebSocket-Accept: ${acceptKey(key)}\r\n\r\n`
    );

    const peer = {
      peerId: null,
      room: null,
      socket,
      send(obj) { if (!socket.destroyed) socket.write(encodeFrame(JSON.stringify(obj))); },
    };

    const parse = createParser((m) => {
      if (m.op === 'close') { removePeer(peer, true); if (!socket.destroyed) socket.destroy(); return; }
      if (m.op === 'ping') { if (!socket.destroyed) socket.write(encodeFrame(m.payload, 0xa)); return; }
      if (m.op !== 'text') return;

      let msg;
      try { msg = JSON.parse(m.payload.toString('utf8')); } catch { return; }
      handle(peer, msg);
    });

    socket.on('data', parse);
    socket.on('close', () => removePeer(peer, true));
    socket.on('error', () => removePeer(peer, true));
  });

  return {
    server,
    // 支持 port=0：由 OS 分配随机端口，并通过回调把真实端口回传给调用方
    listen(port, cb) {
      server.listen(port, '127.0.0.1', () => {
        const actual = server.address().port;
        if (cb) cb(actual);
      });
      return server;
    },
    // 关闭服务：先断开所有连接，再关闭监听
    close(cb) {
      for (const room of rooms.values()) {
        for (const p of room.peers.values()) { if (!p.socket.destroyed) p.socket.destroy(); }
      }
      rooms.clear();
      server.close(() => { if (cb) cb(); });
    },
  };
}

// 便捷入口：启动并打印 SFU_READY 与真实端口
function startSfuServer(port, cb) {
  const sfu = createSfuServer();
  sfu.listen(port, (actualPort) => {
    console.log(`SFU_READY ws://127.0.0.1:${actualPort}`);
    if (cb) cb(actualPort);
  });
  return sfu;
}

module.exports = { createSfuServer, startSfuServer };

if (require.main === module) {
  const port = Number(process.argv[2] || process.env.PORT || 8615);
  startSfuServer(port, () => {});
}
