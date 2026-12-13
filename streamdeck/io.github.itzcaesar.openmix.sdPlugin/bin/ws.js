'use strict';
// A small WebSocket client (RFC 6455) on node:net. Stream Deck runs plugins on Node 20, which has
// no built-in WebSocket, and both peers here (Stream Deck and OpenMix) are plain ws:// on this PC
// or the LAN, so no TLS and no npm packages are needed.
const net = require('node:net');
const crypto = require('node:crypto');
const { EventEmitter } = require('node:events');

const GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';

// One frame. Clients must mask what they send; servers must not.
function encodeFrame(opcode, payload, mask) {
  const data = Buffer.isBuffer(payload) ? payload : Buffer.from(payload ?? '', 'utf8');
  const len = data.length;
  const head = [0x80 | opcode];
  const m = mask ? 0x80 : 0;
  if (len < 126) head.push(m | len);
  else if (len < 65536) head.push(m | 126, len >> 8, len & 255);
  else {
    head.push(m | 127);
    const big = Buffer.alloc(8);
    big.writeBigUInt64BE(BigInt(len));
    head.push(...big);
  }
  if (!mask) return Buffer.concat([Buffer.from(head), data]);
  const key = crypto.randomBytes(4);
  const out = Buffer.from(data);
  for (let i = 0; i < out.length; i++) out[i] ^= key[i & 3];
  return Buffer.concat([Buffer.from(head), key, out]);
}

// Turns a byte stream into whole messages, whatever way TCP splits it. Calls onFrame (opcode, payload).
class FrameParser {
  constructor(onFrame) {
    this.onFrame = onFrame;
    this.buf = Buffer.alloc(0);
    this.fragments = [];
    this.fragmentOpcode = 0;
  }

  push(chunk) {
    this.buf = Buffer.concat([this.buf, chunk]);
    for (;;) {
      if (this.buf.length < 2) return;
      const fin = (this.buf[0] & 0x80) !== 0;
      const opcode = this.buf[0] & 0x0f;
      const masked = (this.buf[1] & 0x80) !== 0;
      let len = this.buf[1] & 0x7f;
      let at = 2;
      if (len === 126) {
        if (this.buf.length < 4) return;
        len = this.buf.readUInt16BE(2);
        at = 4;
      } else if (len === 127) {
        if (this.buf.length < 10) return;
        const big = this.buf.readBigUInt64BE(2);
        if (big > 16n * 1024n * 1024n) throw new Error('frame too large');
        len = Number(big);
        at = 10;
      }
      const keyAt = at;
      if (masked) at += 4;
      if (this.buf.length < at + len) return;
      let payload = this.buf.subarray(at, at + len);
      if (masked) {
        payload = Buffer.from(payload);
        for (let i = 0; i < payload.length; i++) payload[i] ^= this.buf[keyAt + (i & 3)];
      }
      this.buf = this.buf.subarray(at + len);

      if (opcode >= 8) { this.onFrame(opcode, payload); continue; }   // control frames are never fragmented
      if (opcode !== 0) this.fragmentOpcode = opcode;
      this.fragments.push(payload);
      if (fin) {
        const whole = Buffer.concat(this.fragments);
        this.fragments = [];
        this.onFrame(this.fragmentOpcode, whole);
      }
    }
  }
}

// Events: 'open', 'message' (string), 'close' (reason string). send() is ignored until open.
class WebSocketClient extends EventEmitter {
  constructor(url, { timeoutMs = 5000 } = {}) {
    super();
    const u = new URL(url);
    this.open = false;
    this.closed = false;
    this.socket = net.connect({ host: u.hostname, port: Number(u.port || 80) });
    this.socket.setNoDelay(true);
    this.socket.setTimeout(timeoutMs, () => this.close('timed out'));

    const key = crypto.randomBytes(16).toString('base64');
    const expectAccept = crypto.createHash('sha1').update(key + GUID).digest('base64');
    let head = Buffer.alloc(0);
    const parser = new FrameParser((opcode, payload) => {
      if (opcode === 1) this.emit('message', payload.toString('utf8'));
      else if (opcode === 9) this.socket.write(encodeFrame(10, payload, true));
      else if (opcode === 8) this.close('closed by peer');
    });

    this.socket.on('connect', () => {
      this.socket.write(`GET ${u.pathname}${u.search} HTTP/1.1\r\nHost: ${u.host}\r\nUpgrade: websocket\r\n` +
        `Connection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`);
    });
    this.socket.on('data', (chunk) => {
      if (this.open) {
        try { parser.push(chunk); } catch (e) { this.close(e.message); }
        return;
      }
      head = Buffer.concat([head, chunk]);
      const end = head.indexOf('\r\n\r\n');
      if (end < 0) return;
      const response = head.subarray(0, end).toString('latin1');
      const status = Number(response.split(' ')[1]);
      const accept = /\r\nsec-websocket-accept:\s*(\S+)/i.exec(response)?.[1];
      if (status !== 101 || accept !== expectAccept) {
        this.close(status === 401 ? 'pin rejected' : `handshake failed (HTTP ${status || '?'})`);
        return;
      }
      this.open = true;
      this.socket.setTimeout(0);
      this.emit('open');
      const rest = head.subarray(end + 4);
      if (rest.length) parser.push(rest);
    });
    this.socket.on('error', (e) => this.close(e.code || e.message));
    this.socket.on('close', () => this.close('connection closed'));
  }

  send(text) {
    if (this.open && !this.closed) this.socket.write(encodeFrame(1, text, true));
  }

  close(reason = 'closed') {
    if (this.closed) return;
    this.closed = true;
    const wasOpen = this.open;
    this.open = false;
    if (wasOpen && !this.socket.destroyed) this.socket.end(encodeFrame(8, Buffer.alloc(0), true));
    this.socket.destroy();
    this.emit('close', reason);
  }
}

module.exports = { WebSocketClient, FrameParser, encodeFrame, GUID };
