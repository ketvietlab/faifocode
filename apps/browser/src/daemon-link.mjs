import { randomUUID } from "node:crypto";
import net from "node:net";

// The worker's connection to the daemon (browser_tab.view/1): a 4-byte big-endian length and
// compact JSON in the daemon protocol's envelope. It serves the user's view only, so nothing here
// ever fails or delays a browser call. Nothing is logged: the hello carries the token.

// The version of the hello. The answer names the daemon's own.
const PROTOCOL_VERSION = 0;
const MAX_FRAME_BYTES = 1024 * 1024;
// A daemon that stopped reading is left, and gets the full state on the next connection.
const MAX_QUEUED_BYTES = 2 * MAX_FRAME_BYTES;
const DEFAULT_TIMING = { firstDelayMs: 250, maxDelayMs: 15_000, steadyMs: 5_000, helloMs: 5_000, closeMs: 500 };

export function encodeMessage(type, payload, version = PROTOCOL_VERSION) {
  const body = Buffer.from(JSON.stringify({
    protocol_version: version,
    message_id: randomUUID(),
    message_type: type,
    sent_at: new Date().toISOString(),
    payload,
  }));
  const header = Buffer.alloc(4);
  header.writeUInt32BE(body.length);
  return Buffer.concat([header, body]);
}

// Calls `onMessage` for each whole frame and `onBroken` once for a stream that cannot be read on.
export function frameReader(onMessage, onBroken) {
  let buffer = Buffer.alloc(0);
  return (chunk) => {
    buffer = Buffer.concat([buffer, chunk]);
    while (buffer.length >= 4) {
      const length = buffer.readUInt32BE(0);
      if (length > MAX_FRAME_BYTES) {
        buffer = Buffer.alloc(0);
        return onBroken();
      }
      if (buffer.length < 4 + length) return;
      const body = buffer.subarray(4, 4 + length);
      buffer = buffer.subarray(4 + length);
      let message;
      try {
        message = JSON.parse(body.toString("utf8"));
      } catch {
        buffer = Buffer.alloc(0);
        return onBroken();
      }
      onMessage(message);
    }
  };
}

export class DaemonLink {
  #token;

  constructor({ socketPath, token, onReady, onLost, onCommand, timing = {} }) {
    this.socketPath = socketPath;
    this.#token = token;
    this.onReady = onReady;
    this.onLost = onLost;
    this.onCommand = onCommand;
    this.timing = { ...DEFAULT_TIMING, ...timing };
    this.socket = null;
    this.ready = false;
    this.version = PROTOCOL_VERSION;
    this.delayMs = this.timing.firstDelayMs;
    this.retry = null;
    this.started = false;
    this.closed = false;
  }

  start() {
    if (this.started || this.closed) return;
    this.started = true;
    this.connect();
  }

  connect() {
    const socket = net.createConnection(this.socketPath);
    this.socket = socket;
    // The link never keeps the server running.
    socket.unref();
    let readyAt = null;
    const hello = setTimeout(() => socket.destroy(), this.timing.helloMs);
    hello.unref();
    socket.on("connect", () => socket.write(encodeMessage("daemon.hello", { browser_token: this.#token })));
    socket.on("data", frameReader(
      (message) => {
        const type = message?.message_type;
        const payload = message?.payload ?? {};
        if (this.ready) {
          if (typeof type === "string" && type.startsWith("browser_tab.worker.")) {
            this.onCommand(type.slice("browser_tab.worker.".length), payload);
          }
          return;
        }
        if (type !== "daemon.hello.result" || payload.ok !== true || payload.browser !== true) {
          return socket.destroy();
        }
        clearTimeout(hello);
        this.ready = true;
        this.version = Number.isInteger(message.protocol_version) ? message.protocol_version : PROTOCOL_VERSION;
        readyAt = Date.now();
        this.onReady();
      },
      () => socket.destroy(),
    ));
    // "close" follows and handles it.
    socket.on("error", () => {});
    socket.on("close", () => {
      clearTimeout(hello);
      const wasReady = this.ready;
      this.ready = false;
      this.socket = null;
      if (wasReady) this.onLost();
      if (this.closed) return;
      // A daemon that takes the connection and drops it at once keeps the delay growing.
      if (readyAt !== null && Date.now() - readyAt >= this.timing.steadyMs) this.delayMs = this.timing.firstDelayMs;
      this.retry = setTimeout(() => this.connect(), this.delayMs);
      this.retry.unref();
      this.delayMs = Math.min(this.delayMs * 2, this.timing.maxDelayMs);
    });
  }

  send(type, payload) {
    const socket = this.socket;
    if (!this.ready || !socket) return false;
    const message = encodeMessage(type, payload, this.version);
    if (message.length - 4 > MAX_FRAME_BYTES) return false;
    if (socket.writableLength + message.length > MAX_QUEUED_BYTES) {
      socket.destroy();
      return false;
    }
    socket.write(message);
    return true;
  }

  // Sends what is queued and leaves, without waiting long for a daemon that does not read.
  async close() {
    this.closed = true;
    clearTimeout(this.retry);
    const socket = this.socket;
    if (!socket) return;
    if (!this.ready) return socket.destroy();
    await new Promise((resolve) => {
      const limit = setTimeout(() => socket.destroy(), this.timing.closeMs);
      socket.ref();
      socket.once("close", () => {
        clearTimeout(limit);
        resolve();
      });
      socket.end();
    });
  }
}
