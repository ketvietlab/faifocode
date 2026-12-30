import assert from "node:assert/strict";
import fs from "node:fs/promises";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { PNG } from "pngjs";
import { BrowserService } from "../src/browser-service.mjs";
import { drawMarks } from "../src/capture.mjs";
import { LoginStore, filterState } from "../src/login-store.mjs";
import { OriginPolicy } from "../src/origin-policy.mjs";
import { addDevelopmentOrigins, safeUrl } from "../src/redaction.mjs";

const ID = "3f2b8c1a-9d4e-4f7a-b6c2-1a2b3c4d5e6f";
const PASSWORD = "correct-horse-battery";

const PAGE = `<!doctype html><nav><a href="/elsewhere">Menu entry</a></nav>
<main>
  <form onsubmit="event.preventDefault(); done.textContent = 'Signed in ' + password.value;
                  document.cookie = 'who=agent; Path=/'">
    <label>Email <input id="email"></label>
    <label>Password <input id="password" type="password"></label>
    <button>Sign in</button>
  </form>
  <p id="done"></p>
  <button onclick="note.textContent = 'first'">Twin</button><button>Twin</button>
  <p id="note"></p>
  <table>
    <thead><tr><th>Item</th><th>Qty</th><th>Note</th></tr></thead>
    <tbody>
      <tr><td>Apple</td><td><input aria-label="apple qty"></td><td></td></tr>
      <tr><td>Pear</td><td><input aria-label="pear qty"></td>
          <td ondblclick="if (!this.firstChild) { this.innerHTML = '<input id=editor>'; editor.focus(); }"></td></tr>
    </tbody>
  </table>
  <button onclick="loadState.textContent = 'Loading'; fetch('/slow').then(r => r.text()).then(t => loadState.textContent = t)">Load data</button>
  <p id="loadState"></p>
  <div style="height: 2000px"></div>
</main>`;

async function startServer() {
  const server = http.createServer((request, response) => {
    if (request.url === "/slow") {
      setTimeout(() => response.end("Loaded rows"), 900);
      return;
    }
    response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
    response.end(PAGE);
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  return {
    origin: `http://127.0.0.1:${server.address().port}`,
    close: () => new Promise((resolve) => server.close(resolve)),
  };
}

async function start(t) {
  const fixture = await startServer();
  const root = await fs.mkdtemp(path.join(os.tmpdir(), "kp-e2e-"));
  const stateDir = path.join(root, "state");
  const service = new BrowserService({ artifactsDir: path.join(root, "artifacts"), stateDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(root, { recursive: true, force: true });
  });
  const call = (method, params) => service.dispatch(method, params);
  const session = async (options = {}) => {
    const { sessionId } = await call("browser.session.create", { viewport: { width: 800, height: 600 }, ...options });
    const { pageId } = await call("browser.open", { sessionId, url: `${fixture.origin}/orders/${ID}` });
    return { sessionId, pageId };
  };
  return { fixture, root, stateDir, call, session };
}

test("observations keep the root itself and leave excluded parts out", async (t) => {
  const { call, session } = await start(t);
  const page = await session();
  const buttons = await call("browser.observe", { ...page, rootSelector: "main button" });
  assert.deepEqual(buttons.nodes.map((node) => node.name), ["Sign in", "Twin", "Twin", "Load data"]);
  assert.match(buttons.page.url, new RegExp(ID));
  const whole = await call("browser.observe", { ...page, excludeSelector: "nav, table" });
  assert.equal(whole.ariaSnapshot, null);
  assert.ok(!whole.nodes.some((node) => node.name === "Menu entry" || node.role === "table"));
  assert.ok(whole.nodes.some((node) => node.name === "Sign in"));
});

test("actions name their targets, fill cells and type without a snapshot", async (t) => {
  const { call, session } = await start(t);
  const page = await session();
  const done = await call("browser.act", {
    ...page,
    actions: [
      { type: "fill", target: { role: "textbox", name: "Email" }, value: "agent@example.test" },
      { type: "fill", target: { cell: { row: "Pear", column: "Qty" } }, value: "7" },
      { type: "fill", target: { cell: { row: 2, column: "Note" } }, value: "ripe" },
      { type: "type", text: " and sweet" },
      { type: "press", key: "Tab" },
    ],
    observe: { rootSelector: "table" },
  });
  assert.equal(done.outcome, "applied", JSON.stringify(done));
  assert.equal(done.observation.ariaSnapshot, undefined);
  const read = async (selector) =>
    (await call("browser.inspect", { ...page, selector, fields: ["value"] })).elements[0].value;
  assert.equal(await read("[aria-label='pear qty']"), "7");
  assert.equal(await read("#editor"), "ripe and sweet");
  await assert.rejects(
    call("browser.act", { ...page, action: { type: "click", target: { role: "button", name: "Twin" } } }),
    { code: "AMBIGUOUS_TARGET" },
  );
  await assert.rejects(
    call("browser.act", { ...page, action: { type: "click", target: { role: "button", name: "Absent" }, timeoutMs: 300 } }),
    { code: "TARGET_NOT_FOUND" },
  );
});

test("settled waits for data the page asked for", async (t) => {
  const { call, session } = await start(t);
  const page = await session();
  const clicked = await call("browser.act", {
    ...page,
    action: { type: "click", target: { role: "button", name: "Load data" } },
    then: { type: "settled" },
    observe: { rootSelector: "#loadState" },
  });
  assert.equal(clicked.then.outcome, "satisfied");
  assert.equal(clicked.observation.nodes[0].text, "Loaded rows");
});

test("a saved login signs a later session in and reveals nothing", async (t) => {
  const { fixture, stateDir, call, session } = await start(t);
  await fs.mkdir(stateDir, { recursive: true });
  const secrets = path.join(stateDir, "secrets.json");
  await fs.writeFile(secrets, JSON.stringify({
    admin: { origin: fixture.origin, value: PASSWORD },
    other: { origin: "http://localhost:1", value: "another-password" },
  }), { mode: 0o600 });
  const page = await session();
  const password = { role: "textbox", name: "Password" };
  await assert.rejects(
    call("browser.act", { ...page, action: { type: "fill", target: password, secret: "other" } }),
    { code: "SECRET_ORIGIN_MISMATCH" },
  );
  await assert.rejects(
    call("browser.act", { ...page, action: { type: "fill", target: { role: "textbox", name: "Email" }, secret: "admin" } }),
    { code: "SECRET_FIELD_REQUIRED" },
  );
  const signedIn = await call("browser.act", {
    ...page,
    actions: [
      { type: "fill", target: password, secret: "admin" },
      { type: "click", target: { role: "button", name: "Sign in" } },
    ],
    observe: true,
  });
  assert.equal(signedIn.outcome, "applied", JSON.stringify(signedIn));
  // The page shows what was typed; the reply does not.
  assert.ok(!JSON.stringify(signedIn).includes(PASSWORD));
  assert.ok(signedIn.observation.nodes.some((node) => node.text === "Signed in [redacted]"));

  const saved = await call("browser.login.save", { sessionId: page.sessionId, name: "shop.admin" });
  assert.ok(!JSON.stringify(saved).includes("agent\""));
  await call("browser.session.close", { sessionId: page.sessionId });
  const listed = await call("browser.login.list", {});
  assert.deepEqual(listed.logins.map((login) => login.name), ["shop.admin"]);
  assert.deepEqual(listed.secrets.map((secret) => secret.name), ["admin", "other"]);
  assert.ok(!JSON.stringify(listed).includes(PASSWORD));

  const again = await session({ login: "shop.admin" });
  const cookies = await call("browser.inspect", { ...again, selector: "main", fields: ["text"] });
  assert.ok(cookies.elements.length);
  await call("browser.login.forget", { name: "shop.admin" });
  await assert.rejects(call("browser.session.create", { login: "shop.admin" }), { code: "LOGIN_NOT_FOUND" });
  if (process.platform !== "win32") {
    await fs.chmod(secrets, 0o644);
    await assert.rejects(call("browser.login.list", {}), { code: "SECRETS_UNSAFE" });
  }
});

test("saved state keeps only allowed origins and expires", async (t) => {
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), "kp-login-"));
  t.after(() => fs.rm(directory, { recursive: true, force: true }));
  const state = {
    cookies: [{ name: "a", domain: "localhost" }, { name: "b", domain: "example.com" }],
    origins: [{ origin: "http://localhost:3000", localStorage: [] }, { origin: "https://example.com", localStorage: [] }],
  };
  const kept = filterState(state, new OriginPolicy());
  assert.deepEqual(kept.cookies.map((cookie) => cookie.name), ["a"]);
  assert.deepEqual(kept.origins.map((entry) => entry.origin), ["http://localhost:3000"]);
  const store = new LoginStore(directory);
  await store.save("old", kept);
  const record = JSON.parse(await fs.readFile(store.file("old"), "utf8"));
  record.savedAt = "2000-01-01T00:00:00.000Z";
  await fs.writeFile(store.file("old"), JSON.stringify(record));
  await assert.rejects(store.load("old"), { code: "LOGIN_EXPIRED" });
});

test("captures the page or an element, masks, annotates and saves", async (t) => {
  const { root, call, session } = await start(t);
  const page = await session();
  const whole = await call("browser.capture", { ...page, fullPage: true });
  assert.ok(whole.height > 2000);
  const saveAs = path.join(root, "evidence", "form.png");
  const form = await call("browser.capture", {
    ...page,
    selector: "form",
    mask: ["#email"],
    annotate: [{ selector: "form button", label: "submit" }],
    saveAs,
  });
  assert.ok(form.height < 600);
  assert.deepEqual(form.masked, [{ selector: "#email", count: 1 }]);
  assert.equal(form.annotations[0].drawn, 1);
  await assert.rejects(call("browser.capture", { ...page, saveAs }), { code: "FILE_EXISTS" });
  await assert.rejects(call("browser.capture", { ...page, mask: ["#nothing"] }), { code: "MASK_NOT_FOUND" });
  await call("browser.session.close", { sessionId: page.sessionId });
  assert.ok((await fs.stat(saveAs)).size > 0);
});

test("marks stay inside the picture", () => {
  const image = new PNG({ width: 40, height: 30 });
  const marked = PNG.sync.read(drawMarks(PNG.sync.write(image), [{ number: 12, box: { x: -5, y: 25, width: 100, height: 20 } }], 1));
  assert.equal(marked.width, 40);
  assert.ok(marked.data.some((value) => value === 220));
});

test("record ids stay readable only on loopback and development origins", () => {
  const path = `/orders/${ID}`;
  assert.ok(safeUrl(`http://localhost:3000${path}`).endsWith(path));
  assert.ok(safeUrl(`https://shop.example.test${path}`).endsWith("/orders/redacted"));
  addDevelopmentOrigins(["https://dev.example.test", "*"]);
  assert.ok(safeUrl(`https://dev.example.test${path}`).endsWith(path));
  assert.ok(safeUrl(`https://shop.example.test${path}`).endsWith("/orders/redacted"));
  assert.ok(safeUrl("http://localhost/reset/abcdefghijklmnopqrstuvwxyz0123456789").endsWith("/reset/redacted"));
});
