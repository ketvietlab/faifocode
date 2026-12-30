import { setTimeout as sleep } from "node:timers/promises";

// The pictures of one watched page. Chromium's screencast sends a picture for each paint; only
// the newest one waits, and it leaves when the last one sent was taken. The screencast may leave
// out the last paint of a motion, so a page that came to rest is captured once more.

export const FRAME_INTERVAL_MS = 50;
export const MAX_IMAGE_BYTES = 512 * 1024;
const REST_MS = 300;
// The capture itself makes the screencast send a picture, which arrives about then.
const ECHO_MS = 100;
const QUALITY = 80;
const WINDOW_STILL_MS = 1_500;
// Lower quality first, then smaller, until a resting picture fits.
const REDUCTIONS = [
  [60, 1], [40, 1], [25, 1], [40, 0.75], [40, 0.5], [30, 0.35], [25, 0.25], [15, 0.15],
];

const imageBytes = (data) => Buffer.byteLength(data, "base64");

// The pixel size of a JPEG, from its start-of-frame marker.
export function jpegSize(data) {
  const bytes = Buffer.from(data, "base64");
  let offset = 2;
  while (offset + 9 < bytes.length) {
    const marker = bytes[offset + 1];
    if (marker >= 0xc0 && marker <= 0xcf && ![0xc4, 0xc8, 0xcc].includes(marker)) {
      return { width: bytes.readUInt16BE(offset + 7), height: bytes.readUInt16BE(offset + 5) };
    }
    offset += 2 + bytes.readUInt16BE(offset + 2);
  }
  return null;
}

export class Screencast {
  // `send` gets a picture without its number and answers with the number it left with, or null.
  // `allows` says whether a document at an address may be shown.
  constructor({ page, scale, allows, send, windowed = false }) {
    this.page = page;
    this.scale = scale;
    this.allows = allows;
    this.send = send;
    this.windowed = windowed;
    this.url = "";
    // Pictures of an earlier generation are of a document that is gone or may not be shown.
    this.generation = 0;
    this.cdp = null;
    this.stopped = false;
    this.pending = null;
    this.awaiting = null;
    this.sentAt = 0;
    this.lastCast = null;
    this.lastStill = null;
    this.capturing = false;
    this.missed = false;
    this.restTimer = null;
    this.sendTimer = null;
  }

  async start() {
    const cdp = await this.page.context().newCDPSession(this.page);
    if (this.stopped) return cdp.detach().catch(() => {});
    this.cdp = cdp;
    cdp.on("Page.frameNavigated", ({ frame }) => {
      if (frame.parentId) return;
      this.url = frame.url;
      this.drop();
    });
    await cdp.send("Page.enable");
    this.url = (await cdp.send("Page.getFrameTree")).frameTree.frame.url;
    cdp.on("Page.screencastFrame", ({ data, sessionId }) => {
      // Chromium holds the next picture until this one is acknowledged, which bounds the rate.
      setTimeout(() => cdp.send("Page.screencastFrameAck", { sessionId }).catch(() => {}), FRAME_INTERVAL_MS).unref();
      this.painted(data);
    });
    const { width, height } = this.page.viewportSize();
    await cdp.send("Page.startScreencast", {
      format: "jpeg",
      quality: QUALITY,
      maxWidth: Math.round(width * this.scale),
      maxHeight: Math.round(height * this.scale),
    });
    // A page at rest may paint nothing, and its watcher gets a picture all the same.
    await this.rest();
  }

  // Nothing painted or captured before now is sent; the page is captured again once at rest.
  drop() {
    this.generation += 1;
    this.pending = null;
    this.lastCast = null;
    this.lastStill = null;
    this.restLater();
  }

  painted(data) {
    if (!this.stopped && !this.allows(this.url)) return this.drop();

    // The same bytes again are the same picture, such as what a capture of a resting page causes.
    if (this.stopped || data === this.lastCast) return;
    this.lastCast = data;
    if (this.capturing) {
      this.missed = true;
      return;
    }
    // The page changed, so the next resting picture is news even if it repeats an earlier one.
    this.lastStill = null;
    // An oversized picture is skipped; the capture at rest reduces the last one.
    this.offer(imageBytes(data) <= MAX_IMAGE_BYTES ? data : null);
    this.restLater();
  }

  restLater() {
    clearTimeout(this.restTimer);
    this.restTimer = setTimeout(() => this.rest().catch(() => {}), REST_MS);
    this.restTimer.unref();
  }

  async rest() {
    if (this.stopped || this.capturing || !this.cdp || !this.allows(this.url)) return;
    this.capturing = true;
    const generation = this.generation;
    try {
      if (this.windowed) await this.sendWindowStill(generation);
      else await this.sendStill(this.cdp, generation);
    } catch {
      // The page is closing or between documents; its next paint comes here again.
    } finally {
      this.capturing = false;
    }
    // What was painted meanwhile may be newer than the capture. A page at rest paints the same
    // picture for the next capture, which ends this.
    if (this.missed || generation !== this.generation) this.restLater();
    this.missed = false;
  }

  async sendWindowStill(generation) {
    // A window can be minimized during a still capture. A separate, bounded CDP
    // request keeps a pending screenshot from stalling the live screencast.
    const client = await this.page.context().newCDPSession(this.page);
    const deadline = new AbortController();
    try {
      const { bounds } = await client.send("Browser.getWindowForTarget");
      if (bounds.windowState !== "minimized") {
        await Promise.race([
          this.sendStill(client, generation, deadline.signal),
          sleep(WINDOW_STILL_MS, undefined, { signal: deadline.signal, ref: false }),
        ]);
      }
    } finally {
      deadline.abort();
      await client.detach().catch(() => {});
    }
  }

  async sendStill(client, generation, signal = undefined) {
    const current = () => !signal?.aborted && !this.stopped && generation === this.generation;
    const still = await this.capture(QUALITY, undefined, client);
    if (current() && still !== this.lastStill) {
      const fitted = await this.fit(still, client);
      if (current()) {
        this.lastStill = still;
        this.offer(fitted);
      }
    }
    await sleep(ECHO_MS, undefined, { ref: false });
  }

  async capture(quality, scale, client = this.cdp) {
    const params = { format: "jpeg", quality };
    if (scale !== undefined) {
      const { cssVisualViewport } = await client.send("Page.getLayoutMetrics");
      const { pageX: x, pageY: y, clientWidth: width, clientHeight: height } = cssVisualViewport;
      params.clip = { x, y, width, height, scale };
    }
    return (await client.send("Page.captureScreenshot", params)).data;
  }

  async fit(still, client) {
    if (imageBytes(still) <= MAX_IMAGE_BYTES) return still;
    for (const [quality, scale] of REDUCTIONS) {
      const data = await this.capture(quality, scale, client);
      if (imageBytes(data) <= MAX_IMAGE_BYTES) return data;
    }
    return null;
  }

  // Replaces whatever waits: an older picture is never sent after a newer paint.
  offer(data) {
    this.pending = data;
    this.pump();
  }

  taken(frame) {
    if (frame !== this.awaiting) return;
    this.awaiting = null;
    this.pump();
  }

  pump() {
    if (this.stopped || this.sendTimer || this.awaiting !== null || this.pending === null) return;
    const wait = this.sentAt + FRAME_INTERVAL_MS - performance.now();
    if (wait > 0) {
      this.sendTimer = setTimeout(() => {
        this.sendTimer = null;
        this.pump();
      }, Math.ceil(wait));
      this.sendTimer.unref();
      return;
    }
    const data = this.pending;
    this.pending = null;
    const size = jpegSize(data);
    const frame = size && this.send({ ...size, format: "jpeg", data });
    if (frame === null) return;
    this.awaiting = frame;
    this.sentAt = performance.now();
  }

  async stop() {
    this.stopped = true;
    this.pending = null;
    clearTimeout(this.restTimer);
    clearTimeout(this.sendTimer);
    const cdp = this.cdp;
    this.cdp = null;
    await cdp?.send("Page.stopScreencast").catch(() => {});
    await cdp?.detach().catch(() => {});
  }
}
