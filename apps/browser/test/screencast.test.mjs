import assert from "node:assert/strict";
import { EventEmitter } from "node:events";
import test from "node:test";
import { setTimeout as sleep } from "node:timers/promises";
import { BrowserTab } from "../src/browser-tab.mjs";
import { MAX_IMAGE_BYTES, Screencast } from "../src/screencast.mjs";

// A stand-in for Chromium's side of one page, so that the order of paints, captures and
// navigations is exact.

// Enough of a JPEG to have a size, told apart by its name.
function jpeg(name, bytes = 0) {
  const header = Buffer.from([0xff, 0xd8, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x01, 0xe0, 0x02, 0x80]);
  return Buffer.concat([header, Buffer.from(name), Buffer.alloc(bytes)]).toString("base64");
}
const nameOf = (data) => Buffer.from(data, "base64").subarray(11).toString().replaceAll("\0", "");

const HOME = "http://127.0.0.1/";
const REFUSED = "data:text/html,secret";

async function watch(t, screen) {
  const cdp = new EventEmitter();
  const world = { url: HOME, screen, sent: [] };
  // What Chromium's screen shows: a full capture as large as it is, a reduced one smaller.
  const picture = (clip) => (clip ? jpeg(`${world.screen.name}-reduced`) : jpeg(world.screen.name, world.screen.bytes));
  cdp.send = async (method, params) => {
    if (method === "Page.captureScreenshot" && world.held) {
      const data = picture(params.clip);
      await world.held;
      return { data };
    }
    if (method === "Page.getFrameTree") return { frameTree: { frame: { id: "main", url: world.url } } };
    if (method === "Page.getLayoutMetrics") {
      return { cssVisualViewport: { pageX: 0, pageY: 0, clientWidth: 640, clientHeight: 480 } };
    }
    if (method === "Page.captureScreenshot") return { data: picture(params.clip) };
    return {};
  };
  cdp.detach = async () => {};
  const allows = (url) => url === HOME;
  const cast = new Screencast({
    page: {
      context: () => ({ newCDPSession: async () => cdp }),
      viewportSize: () => ({ width: 640, height: 480 }),
    },
    scale: 1,
    allows,
    send: ({ data }) => (allows(world.url) ? world.sent.push(nameOf(data)) : null),
  });
  t.after(() => cast.stop());
  world.paint = (next) => {
    world.screen = next;
    cdp.emit("Page.screencastFrame", { data: picture(), sessionId: 1 });
  };
  world.navigate = (url) => {
    world.url = url;
    cdp.emit("Page.frameNavigated", { frame: { id: "main", url } });
  };
  // Takes pictures until no more come.
  world.rest = async () => {
    let count = -1;
    while (count !== world.sent.length) {
      count = world.sent.length;
      const end = Date.now() + 800;
      while (Date.now() < end) {
        cast.taken(cast.awaiting);
        await sleep(10);
      }
    }
  };
  world.cast = cast;
  await cast.start();
  return world;
}

test("a picture painted while the page was refused is never sent", async (t) => {
  const world = await watch(t, { name: "home" });
  await sleep(100);
  assert.deepEqual(world.sent, ["home"]);
  // The first is not taken, so what comes next waits.
  world.navigate(REFUSED);
  world.paint({ name: "secret" });
  await sleep(600);
  world.navigate(HOME);
  world.screen = { name: "back" };
  await world.rest();
  assert.deepEqual(world.sent, ["home", "back"]);
});

test("a capture that was running while the page was refused is never sent", async (t) => {
  const world = await watch(t, { name: "home" });
  await world.rest();
  world.navigate(REFUSED);
  world.screen = { name: "secret" };
  // The capture takes the refused picture and ends after the page is allowed again.
  let release;
  world.held = new Promise((resolve) => (release = resolve));
  world.url = HOME;
  const running = world.cast.rest();
  world.navigate(HOME);
  world.held = null;
  world.screen = { name: "back" };
  release();
  await running;
  await world.rest();
  assert.deepEqual(world.sent, ["home", "back"]);
});

test("a resting page is sent again after it returns from another picture", async (t) => {
  const large = { name: "large", bytes: MAX_IMAGE_BYTES };
  const world = await watch(t, large);
  await world.rest();
  world.paint({ name: "other" });
  await sleep(100);
  // Back before the page came to rest on the other picture.
  world.paint(large);
  await world.rest();
  assert.equal(world.sent.at(-1), "large-reduced", `${world.sent}`);
  assert.ok(world.sent.includes("other"));
});

test("the page the agent used is listed even when it is older than the newest 64", () => {
  const tab = new BrowserTab({ socketPath: "unused", token: "unused", turn: {}, isAllowed: () => true });
  const session = { environment: { viewport: { width: 640, height: 480 } } };
  for (let order = 1; order <= 70; order += 1) {
    const page = Object.assign(new EventEmitter(), {
      isClosed: () => false, url: () => HOME, title: async () => "", mainFrame: () => null,
    });
    tab.add(session, { pageId: `page-${order}`, order, page });
  }
  tab.use("page-70");
  tab.use("page-1");
  const state = tab.state();
  assert.equal(state.active_page_id, "page-1");
  assert.equal(state.pages.length, 64);
  assert.deepEqual(state.pages.map((page) => page.page_id),
    ["page-1", ...Array.from({ length: 63 }, (_, index) => `page-${index + 8}`)]);
});
