import { DaemonLink } from "./daemon-link.mjs";
import { safeUrl } from "./redaction.mjs";
import { Screencast } from "./screencast.mjs";

// What the user's browser tabs show of this worker (browser_tab.view/1): the pages with their
// state, the agent's actions, the pictures of watched pages, and the daemon's Stop. Every method
// returns at once, so none of it delays a browser call.

const MAX_PAGES = 64;
const MAX_TITLE_CHARS = 256;
const MAX_ADDRESS_CHARS = 2048;
// A browser that exits closes its pages before it says that it disconnected.
const EXIT_NOTICE_MS = 100;
const ACTIONS = {
  click: "click",
  check: "click",
  fill: "type",
  press: "press",
  hover: "hover",
  select: "select",
  scroll: "scroll",
  navigate: "navigate",
  history: "navigate",
  reload: "navigate",
};

// Takes the daemon's variables out of the environment, so that no child process inherits them.
export function takeBrowserTabEnv(env) {
  const socketPath = env.FAIFOCODE_BROWSER_TAB_SOCKET;
  const token = env.FAIFOCODE_BROWSER_TAB_TOKEN;
  delete env.FAIFOCODE_BROWSER_TAB_SOCKET;
  delete env.FAIFOCODE_BROWSER_TAB_TOKEN;
  return socketPath && token ? { socketPath, token } : null;
}

export function cleanTitle(title) {
  // Controls, line separators and what overrides the direction of the text around it.
  const unsafe = /[\p{Cc}\u061c\u200e\u200f\u2028-\u202e\u2066-\u2069]/gu;
  return Array.from(String(title ?? "").replace(unsafe, "")).slice(0, MAX_TITLE_CHARS).join("");
}

function originOf(url) {
  try {
    const { origin } = new URL(url);
    return origin === "null" ? "" : origin;
  } catch {
    return "";
  }
}

export class BrowserTab {
  constructor({ socketPath, token, timing, turn, isAllowed }) {
    this.turn = turn;
    this.isAllowed = isAllowed;
    // By page id, in the order they were reported.
    this.pages = new Map();
    // The pages the agent used, the last one last.
    this.used = [];
    this.closed = [];
    this.stateScheduled = false;
    this.link = new DaemonLink({
      socketPath,
      token,
      timing,
      onReady: () => this.sendState(),
      onLost: () => this.lost(),
      onCommand: (name, payload) => this.command(name, payload),
    });
  }

  start() {
    this.link.start();
  }

  add(session, record) {
    if (this.pages.has(record.pageId) || record.loading || record.gone || record.page.isClosed()) return;
    const entry = { session, record, title: "", frames: 0, cast: null };
    this.pages.set(record.pageId, entry);
    const changed = () => this.changed(record);
    record.page.on("load", changed);
    record.page.on("framenavigated", (frame) => {
      if (frame === record.page.mainFrame()) changed();
    });
    this.changed(record);
  }

  use(pageId) {
    if (this.used.at(-1) === pageId) return;
    this.used = this.used.filter((id) => id !== pageId);
    this.used.push(pageId);
    this.scheduleState();
  }

  // The address or title may have changed.
  changed(record) {
    const entry = this.pages.get(record.pageId);
    if (!entry) return;
    this.scheduleState();
    record.page.title().then(
      (title) => {
        const clean = cleanTitle(title);
        if (clean === entry.title) return;
        entry.title = clean;
        this.scheduleState();
      },
      () => {},
    );
  }

  close_(pageId, reason) {
    const entry = this.pages.get(pageId);
    if (!entry) return;
    this.pages.delete(pageId);
    this.used = this.used.filter((id) => id !== pageId);
    entry.cast?.stop();
    this.closed.push({ page_id: pageId, reason });
    if (this.closed.length > MAX_PAGES) this.closed.shift();
    this.scheduleState();
  }

  // Without a reason the page closed by itself, or with its browser.
  gone(record, reason, browser) {
    record.gone = true;
    if (reason) return this.close_(record.pageId, reason);
    setTimeout(() => {
      this.close_(record.pageId, browser.isConnected() ? "closed" : "browser_exited");
    }, EXIT_NOTICE_MS).unref();
  }

  // Call before the action and call what this returns after it succeeded. The point is where the
  // node was; a node that had to be scrolled into view is read again afterwards. Neither read is
  // waited for.
  track(record, type, handle, viewport) {
    const box = () => handle?.boundingBox().catch(() => null) ?? Promise.resolve(null);
    const before = box();
    return () => {
      const after = box();
      Promise.all([before, after]).then(([first, second]) => {
        const center = (bounds) =>
          bounds && { x: Math.round(bounds.x + bounds.width / 2), y: Math.round(bounds.y + bounds.height / 2) };
        const inView = (point) =>
          point && point.x >= 0 && point.y >= 0 && point.x < viewport.width && point.y < viewport.height;
        let point = center(first);
        if (!inView(point)) point = center(second);
        if (!handle && type === "scroll") point = { x: viewport.width / 2, y: viewport.height / 2 };
        this.activity(record.pageId, type, inView(point) ? point : null);
      });
    };
  }

  activity(pageId, type, point = null) {
    if (!this.pages.has(pageId) || !ACTIONS[type]) return;
    // The state that introduces the page goes first.
    this.flushState();
    this.link.send("browser_tab.worker.activity", { page_id: pageId, action: ACTIONS[type], ...point });
  }

  state() {
    const opened = [...this.pages.values()].sort((left, right) => left.record.order - right.record.order);
    const latest = this.used.findLast((id) => this.pages.has(id));
    const listed = opened.slice(-MAX_PAGES);
    // The page the agent used last is listed however old it is.
    const used = this.pages.get(latest);
    if (used && !listed.includes(used)) listed.splice(0, 1, used);
    const pages = listed.map((entry) => {
      const { page, pageId } = entry.record;
      const url = page.url();
      const { width, height } = entry.session.environment.viewport;
      return {
        page_id: pageId,
        title: entry.title,
        origin: originOf(url),
        address: safeUrl(url).slice(0, MAX_ADDRESS_CHARS),
        width,
        height,
        state: this.isAllowed(entry.session, page.url()) ? "open" : "refused",
      };
    });
    return { active_page_id: latest ?? pages.at(-1)?.page_id ?? "", pages, closed: [...this.closed] };
  }

  scheduleState() {
    if (this.stateScheduled) return;
    this.stateScheduled = true;
    setImmediate(() => this.flushState());
  }

  flushState() {
    if (this.stateScheduled) this.sendState();
  }

  sendState() {
    this.stateScheduled = false;
    this.link.send("browser_tab.worker.state", this.state());
  }

  command(name, payload) {
    if (name === "turn") return this.turn.setState(payload.state);
    const entry = this.pages.get(payload.page_id);
    if (!entry) return;
    if (name === "next") return entry.cast?.taken(payload.frame);
    if (name !== "watch" && name !== "unwatch") return;
    entry.cast?.stop();
    entry.cast = null;
    if (name === "unwatch") return;
    const cast = new Screencast({
      page: entry.record.page,
      scale: entry.session.environment.deviceScaleFactor,
      allows: (url) => this.isAllowed(entry.session, url),
      send: (picture) => {
        if (!this.isAllowed(entry.session, entry.record.page.url())) return null;
        const frame = entry.frames + 1;
        if (!this.link.send("browser_tab.worker.frame", { page_id: payload.page_id, frame, ...picture })) return null;
        entry.frames = frame;
        return frame;
      },
    });
    entry.cast = cast;
    // A page that closes meanwhile needs no pictures.
    cast.start().catch(() => cast.stop());
  }

  // Without a connection the turn counts as running and nobody watches.
  lost() {
    this.turn.setState("running");
    for (const entry of this.pages.values()) {
      entry.cast?.stop();
      entry.cast = null;
    }
  }

  async close() {
    this.flushState();
    await this.link.close();
  }
}
