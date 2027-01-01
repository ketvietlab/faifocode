// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { randomUUID } from "node:crypto";
import { once } from "node:events";
import fs from "node:fs/promises";
import { createServer } from "node:http";
import os from "node:os";
import path from "node:path";
import { createInterface } from "node:readline";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { BrowserService } from "../src/browser-service.mjs";
import { basicAddressChecks, fenceBasicChallenges } from "../src/http-basic-auth.mjs";
import { LIMITS } from "../src/protocol.mjs";

const appRoot = fileURLToPath(new URL("../", import.meta.url));

async function listen(t, handler) {
  const server = createServer(handler).listen(0, "127.0.0.1");
  await once(server, "listening");
  t.after(async () => {
    server.closeAllConnections();
    await new Promise((resolve) => server.close(resolve));
  });
  return `http://127.0.0.1:${server.address().port}`;
}

function html(response, body) {
  response.writeHead(200, { "content-type": "text/html" }).end(`<!doctype html>${body}`);
}

function challenge(response, scheme = "Basic") {
  response.writeHead(401, { "www-authenticate": `${scheme} realm="Fixture", nonce="fixture"` }).end("Login required");
}

async function fixture(t) {
  const username = `user-${randomUUID()}`;
  const password = `pass-${randomUUID()}`;
  const encoded = Buffer.from(`${username}:${password}`).toString("base64");
  const expected = `Basic ${encoded}`;
  const hits = [];
  const outsideHits = [];
  const outside = await listen(t, (request, response) => {
    outsideHits.push({ url: request.url, auth: request.headers.authorization });
    if (request.url === "/foreign-challenge") return challenge(response);
    html(response, "<title>Other origin</title>");
  });
  const origin = await listen(t, (request, response) => {
    hits.push({ url: request.url, auth: request.headers.authorization });
    if (request.url === "/not-basic") return challenge(response, "Digest");
    if (request.url === "/public") return html(response, "<title>Public</title>");
    if (request.url === "/manual") {
      if (request.headers.authorization !== "Bearer fixture") return challenge(response);
      response.setHeader("set-cookie", "signed=fixture; Path=/");
      return html(response, "<title>Manual login</title>");
    }
    if (request.url === "/cookie") return html(response, `<title>${request.headers.cookie ? "Has cookie" : "No cookie"}</title>`);
    if (request.url === "/response-type") {
      const contentType = "text/plain; note=";
      response.writeHead(200, { "content-type": `${contentType}${"x".repeat(201 - contentType.length - password.length)}${password}` }).end();
      return;
    }
    if (request.headers.authorization !== expected) return challenge(response);
    if (request.url === "/protected/redirect") {
      response.writeHead(302, { location: `${outside}/redirected` }).end();
      return;
    }
    if (request.url === "/inspect-boundaries") {
      const atBoundary = (limit, secret, cut) => `${"x".repeat(limit - secret.length + cut)}${secret}`;
      const text = atBoundary(LIMITS.inspectTextChars, `Basic ${encoded}`, 1);
      const data = atBoundary(LIMITS.inspectAttributeChars, encoded, 6);
      const value = atBoundary(LIMITS.inspectValueChars, password, 6);
      return html(response, `<main>
        <button id="boundary" aria-label="Inspect fixture" data-echo="${data}" data-large="${data}${"x".repeat(3_000)}">${text}</button>
        <input id="reflected" value="${value}">
        <span id="unpadded">Basic ${encoded.replace(/=+$/, "")}</span>
      </main>`);
    }
    if (request.url === "/observe-boundaries") {
      const atBoundary = (limit) => `${"x".repeat(limit - password.length + 1)}${password}`;
      return html(response, `<main>
        <button data-testid="observe-cutoff" aria-label="${atBoundary(200)}">${atBoundary(300)}</button>
        <button data-testid="action-cutoff" aria-label="${atBoundary(120)}">Action</button>
        <button data-testid="withheld" aria-label="${atBoundary(200)}${"x".repeat(3_000)}">Oversized</button>
        <button aria-label="${atBoundary(1024)}">Semantic</button>
        <button>${atBoundary(1024)}</button>
      </main>`);
    }
    html(response, `<title>Authorized</title>
      <main><p id="echo">${username} ${password} ${encoded}</p>
      <a href="${outside}/popup" target="_blank">New tab</a>
      <input aria-label="Password" type="password">
      <iframe src="${outside}/frame"></iframe><img src="${outside}/pixel">
      <script>
        console.info(${JSON.stringify(expected + " " + password)});
        localStorage.setItem("reflected", ${JSON.stringify(encoded)});
        fetch("/echo/${password}");
      </script></main>`);
  });
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), "faifocode-basic-auth-"));
  t.after(() => fs.rm(directory, { recursive: true, force: true }));
  const credential = { type: "http-basic", origin, username, password };
  await fs.writeFile(path.join(directory, "secrets.json"), JSON.stringify({
    basic: credential,
    wrong: { ...credential, password: `${password}-wrong` },
    form: { origin, value: `form-${randomUUID()}` },
    insecure: { ...credential, origin: "http://app.example" },
    malformed: { ...credential, origin: `${origin}/?` },
    mixed: { ...credential, value: password },
    otherPort: { ...credential, origin: outside },
    otherHost: { ...credential, origin: origin.replace("127.0.0.1", "localhost") },
    otherScheme: { ...credential, origin: origin.replace("http:", "https:") },
  }), { mode: 0o600 });
  return { username, password, encoded, expected, hits, outsideHits, outside, origin, directory };
}

const useBasic = (secret = "basic") => ({ httpBasicAuth: { secret } });

test("Chromium supplies Basic Auth only after a matching server challenge and keeps it inside its context", async (t) => {
  const { origin, outside, directory, hits, outsideHits, expected, username, password, encoded } = await fixture(t);
  const artifactsDir = path.join(directory, "artifacts");
  const service = new BrowserService({ stateDir: directory, artifactsDir });
  t.after(() => service.close());
  const call = service.dispatch.bind(service);
  const create = (options) => call("browser.session.create", options).then(({ sessionId }) => sessionId);
  const open = async (sessionId, url) => call("browser.open", { sessionId, url, waitUntil: "load" });
  const denied = async (sessionId, url) => {
    const opened = await open(sessionId, url).catch((error) => {
      assert.equal(error.code, "NAVIGATION_FAILED");
      return null;
    });
    assert.notEqual(opened?.title, "Authorized");
  };
  const sessionId = await create(useBasic());
  await open(sessionId, `${origin}/public`);
  await open(sessionId, `${origin}/not-basic`);
  assert.deepEqual(hits.slice(0, 2).map(({ auth }) => auth), [undefined, undefined]);
  assert.equal(hits.filter(({ url }) => url === "/not-basic").length, 1);
  const manual = await call("browser.session.request", { sessionId, url: `${origin}/manual`, headers: { authorization: "Bearer fixture" } });
  assert.equal(manual.status, 200);
  await call("browser.login.save", { sessionId, name: "fixture" });
  const { pageId, title } = await open(sessionId, `${origin}/protected/screen`);
  assert.equal(title, "Authorized");
  assert.deepEqual(hits.filter(({ url }) => url === "/protected/screen").map(({ auth }) => auth), [undefined, expected]);
  const page = { sessionId, pageId };
  await call("browser.act", { ...page, action: { type: "click", target: { role: "link", name: "New tab" } } });
  await open(sessionId, `${origin}/protected/redirect`);
  await denied(sessionId, `${outside}/foreign-challenge`);
  for (const url of ["/frame", "/pixel", "/popup", "/redirected", "/foreign-challenge"]) {
    const matching = outsideHits.filter((hit) => hit.url === url);
    assert.ok(matching.length, url);
    assert.ok(matching.every(({ auth }) => auth === undefined), url);
  }
  const request = (path) => call("browser.session.request", { sessionId, url: path });
  assert.equal((await request(`${origin}/api`)).status, 401);
  assert.deepEqual(hits.filter(({ url }) => url === "/api").map(({ auth }) => auth), [undefined]);
  assert.equal((await request(`${outside}/foreign-challenge`)).status, 401);
  assert.equal(outsideHits.filter(({ url }) => url === "/redirected").length, 1);
  for (const [method, params] of [
    ["browser.logs", { ...page, detail: "full" }], ["browser.network", { ...page }],
    ["browser.observe", { ...page, detail: "full" }], ["browser.observe", { ...page, view: { mode: "tree" } }],
    ["browser.inspect", { ...page, selector: "#echo", fields: ["text"], compact: true }],
  ]) {
    const reply = JSON.stringify(await call(method, params));
    for (const value of [username, password, encoded]) assert.ok(!reply.includes(value), method);
    assert.match(reply, /redacted/);
  }
  await assert.rejects(call("browser.capture", page), { code: "BASIC_AUTH_CAPTURE_UNAVAILABLE" });
  await assert.rejects(call("browser.login.save", { sessionId, name: "fixture" }), { code: "LOGIN_UNSAFE" });
  await assert.rejects(fs.stat(artifactsDir), { code: "ENOENT" });
  await assert.rejects(call("browser.act", {
    ...page, action: { type: "fill", target: { role: "textbox", name: "Password" }, secret: "basic" },
  }), { code: "SECRET_NOT_FOUND" });
  await call("browser.session.close", { sessionId });
  for (const options of [{ login: "fixture" }, useBasic("wrong")]) {
    const other = await create(options);
    if (options.login) assert.equal((await open(other, `${origin}/cookie`)).title, "Has cookie");
    await denied(other, `${origin}/protected/screen`);
    assert.equal((await call("browser.session.request", { sessionId: other, url: `${origin}/api` })).status, 401);
    await call("browser.session.close", { sessionId: other });
  }
});

test("Inspect redacts credentials before clipping text, attributes and values", async (t) => {
  const { origin, directory, encoded, password } = await fixture(t);
  const service = new BrowserService({ stateDir: directory });
  t.after(() => service.close());
  const call = service.dispatch.bind(service);
  const { sessionId } = await call("browser.session.create", useBasic());
  try {
    const { pageId } = await call("browser.open", { sessionId, url: `${origin}/inspect-boundaries` });
    const page = { sessionId, pageId };
    const inspect = (params) => call("browser.inspect", { ...page, ...params });
    const { snapshotId, nodes } = await call("browser.observe", page);
    const nodeRef = nodes.find(({ name }) => name === "Inspect fixture").ref;
    // This fixture loses only the terminal padding at the legacy text cut.
    assert.match(encoded, /=$/);
    const boundary = (element) => {
      assert.ok(!element.text.includes(encoded.slice(0, 20)), "Basic token crossed the text limit");
      assert.ok(!element.attributes["data-echo"].includes(encoded.slice(0, 20)), "Basic token crossed the attribute limit");
      assert.ok(element.text.length <= LIMITS.inspectTextChars + 1);
      assert.ok(element.attributes["data-echo"].length <= LIMITS.inspectAttributeChars + 1);
    };
    const fields = ["text", "attributes"];
    const { elements: [button] } = await inspect({ selector: "#boundary", fields });
    boundary(button);
    assert.equal(button.attributes["data-large"], "[redacted]");
    const { elements: [fromRef] } = await inspect({ target: { nodeRef }, expectedSnapshotId: snapshotId, fields });
    boundary(fromRef);
    for (const compact of [false, true]) {
      const { elements: [input] } = await inspect({ selector: "#reflected", fields: ["value"], compact });
      assert.ok(!input.value.includes(password.slice(0, 20)), "Basic password crossed the value limit");
      assert.ok(input.value.length <= LIMITS.inspectValueChars + 1);
    }
    const { elements: [compact] } = await inspect({ selector: "#boundary", fields, compact: true });
    boundary(compact);
    const { elements: [unpadded] } = await inspect({ selector: "#unpadded", fields: ["text"] });
    assert.equal(unpadded.text, "Basic [redacted]");
  } finally {
    await call("browser.session.close", { sessionId });
  }
});

test("Observe redacts Basic Auth credentials before capping node names and text", async (t) => {
  const { origin, directory, password } = await fixture(t);
  const service = new BrowserService({ stateDir: directory });
  t.after(() => service.close());
  const call = service.dispatch.bind(service);
  const { sessionId } = await call("browser.session.create", useBasic());
  try {
    const { pageId } = await call("browser.open", { sessionId, url: `${origin}/observe-boundaries` });
    const page = { sessionId, pageId };
    const secretPrefix = password.slice(0, 20);
    for (const detail of ["full", "summary"]) {
      const { snapshotId, nodes } = await call("browser.observe", { ...page, detail });
      const observed = nodes.find(({ stableId }) => stableId === "observe-cutoff");
      const leaked = ["name", "text"].filter((field) => observed[field].includes(secretPrefix));
      assert.deepEqual(leaked, [], "Basic password crossed the node name or text limit");
      assert.ok(observed.name.length <= 200 && observed.text.length <= 300);
      assert.equal(nodes.find(({ stableId }) => stableId === "withheld").name, "[redacted]");
      const target = detail === "full" ? observed : nodes.find(({ stableId }) => stableId === "action-cutoff");
      const acted = await call("browser.act", { ...page, expectedSnapshotId: snapshotId,
        action: { type: "click", target: { nodeRef: target.ref } } });
      assert.equal(acted.outcome, "applied");
      assert.ok(!acted.target.name.includes(secretPrefix), "Basic password crossed the action target limit");
    }
    const response = await call("browser.session.request", { sessionId, url: `${origin}/response-type` });
    assert.ok(!response.contentType.includes(secretPrefix), "Basic password crossed the content type limit");
    const tree = await call("browser.observe", { ...page, view: { mode: "tree" } });
    const found = await call("browser.inspect", { ...page, query: {
      type: "find", version: tree.view.version, role: "button", name: secretPrefix, exact: false,
    } });
    assert.equal(found.matchCount, 0, "Semantic lookup must use redacted names");
  } finally {
    await call("browser.session.close", { sessionId });
  }
});

test("the Chromium adapter rejects proxy, non-Basic and mismatched challenges", () => {
  const forwarded = [];
  const cancelled = [];
  const session = { send: async (method, params) => cancelled.push({ method, params }) };
  const transport = { onmessage: (message) => forwarded.push(message) };
  const connection = { _transport: transport, _sessions: new Map([["target", session]]) };
  const browser = { _connection: { toImpl: () => ({ _session: { _connection: connection } }) } };
  fenceBasicChallenges(browser);
  const origin = "https://example.test";
  const challenges = [
    { source: "Proxy", scheme: "basic", origin },
    { source: "Server", scheme: "digest", origin },
    { source: "Server", scheme: "basic", origin: `${origin}:444` },
    { source: "Server", scheme: "basic", origin: origin.replace("https:", "http:") },
    { source: "Server", scheme: "basic", origin },
  ];
  for (const [index, authChallenge] of challenges.entries()) {
    transport.onmessage({
      method: "Fetch.authRequired", sessionId: "target",
      params: { authChallenge, requestId: String(index), request: { url: `${origin}/page` } },
    });
  }
  assert.equal(forwarded.length, 1);
  assert.equal(cancelled.length, 4);
  assert.ok(cancelled.every(({ method, params }) => method === "Fetch.continueWithAuth" &&
    Object.keys(params.authChallengeResponse).length === 1 && params.authChallengeResponse.response === "CancelAuth"));
});

test("secret aliases and the narrowed origin policy are checked before Chromium starts", async (t) => {
  const { origin, directory, username, password } = await fixture(t);
  const service = new BrowserService({ stateDir: directory });
  t.after(() => service.close());
  for (const [alias, code] of [
    ["missing", "SECRET_NOT_FOUND"], ["form", "SECRET_NOT_FOUND"],
    ["malformed", "SECRET_INVALID"], ["insecure", "SECRET_INVALID"], ["mixed", "SECRET_INVALID"],
    ["otherPort", "SECRET_ORIGIN_MISMATCH"], ["otherHost", "SECRET_ORIGIN_MISMATCH"], ["otherScheme", "SECRET_ORIGIN_MISMATCH"],
  ]) {
    await assert.rejects(service.dispatch("browser.session.create", {
      ...useBasic(alias), allowedOrigins: [origin],
    }), (error) => error.code === code && !error.message.includes(username) && !error.message.includes(password));
  }
  const debug = process.env.PWDEBUG;
  try {
    process.env.PWDEBUG = "1";
    await assert.rejects(service.dispatch("browser.session.create", useBasic()), { code: "BASIC_AUTH_UNAVAILABLE" });
  } finally {
    if (debug === undefined) delete process.env.PWDEBUG;
    else process.env.PWDEBUG = debug;
  }
  if (process.platform !== "win32") {
    await fs.chmod(path.join(directory, "secrets.json"), 0o644);
    await assert.rejects(service.dispatch("browser.session.create", useBasic()), { code: "SECRETS_UNSAFE" });
  }
  assert.equal(service.browser, null);
  const checks = basicAddressChecks({ origin: "http://localhost" });
  assert.equal(checks.url("http://localhost/", "203.0.113.1"), false);
  assert.equal(checks.authority("localhost:80", "203.0.113.1"), false);
  assert.equal(checks.authority("localhost:80", "::1"), true);
  assert.equal(checks.authority("localhost:443", "203.0.113.1"), true);
});

async function transport(t, kind, env) {
  const stderr = [];
  const collect = (stream) => stream?.on("data", (data) => stderr.push(data));
  if (kind === "MCP") {
    const client = new Client({ name: "basic-auth-test", version: "1" });
    const worker = new StdioClientTransport({
      command: process.execPath, args: ["src/mcp.mjs"], cwd: appRoot, env, stderr: "pipe",
    });
    t.after(() => client.close());
    await client.connect(worker);
    collect(worker.stderr);
    const names = { "browser.session.create": "browser_create_session", "browser.session.close": "browser_close_session" };
    return {
      stderr,
      schema: async () => (await client.listTools()).tools.find(({ name }) => name === names["browser.session.create"]).inputSchema,
      async call(method, params) {
        const reply = await client.callTool({ name: names[method] ?? method.replaceAll(".", "_"), arguments: params });
        return { reply, result: reply.structuredContent, error: Boolean(reply.isError) };
      },
    };
  }
  const worker = spawn(process.execPath, ["src/cli.mjs"], { cwd: appRoot, env, stdio: ["pipe", "pipe", "pipe"] });
  const closed = once(worker, "close");
  t.after(async () => { worker.stdin.end(); await closed; });
  collect(worker.stderr);
  const lines = createInterface({ input: worker.stdout })[Symbol.asyncIterator]();
  let id = 0;
  async function call(method, params) {
    worker.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", id: ++id, method, params })}\n`);
    const { value } = await lines.next();
    const reply = JSON.parse(value);
    assert.equal(reply.id, id);
    return { reply, result: reply.result, error: Boolean(reply.error) };
  }
  return { stderr, call, schema: async () => (await call("browser.protocol.schema")).result.methods["browser.session.create"].params };
}

for (const kind of ["MCP", "JSON-RPC"]) {
  test(`${kind} advertises the alias-only schema and keeps credentials out of replies`, async (t) => {
    const { directory, origin, username, password, encoded } = await fixture(t);
    const { call, schema, stderr } = await transport(t, kind, {
      ...process.env,
      FAIFOCODE_BROWSER_STATE_DIR: directory,
      FAIFOCODE_BROWSER_ARTIFACTS: path.join(directory, "artifacts"),
      FAIFOCODE_BROWSER_ALLOWED_ORIGINS: origin,
      FAIFOCODE_BROWSER_WINDOW: "0",
    });
    const assertClean = (text) => {
      for (const value of [username, password, encoded]) assert.ok(!text.includes(value));
    };
    const invoke = async (method, input, error = false) => {
      const result = await call(method, input);
      assertClean(JSON.stringify(result.reply));
      assert.equal(result.error, error, method);
      return result.result;
    };
    assert.deepEqual(Object.keys((await schema()).properties.httpBasicAuth.properties), ["secret"]);
    assert.equal((await invoke("browser.capabilities", {})).httpBasicAuth, true);
    await invoke("browser.session.create", { httpBasicAuth: { secret: "basic", username, password } }, true);
    await invoke("browser.session.create", useBasic("no-alias"), true);
    const { sessionId } = await invoke("browser.session.create", useBasic());
    try {
      const page = await invoke("browser.open", { sessionId, url: `${origin}/protected/screen`, observe: true });
      assert.equal(page.title, "Authorized");
      await invoke("browser.logs", { sessionId, pageId: page.pageId });
    } finally {
      await invoke("browser.session.close", { sessionId });
    }
    assertClean(Buffer.concat(stderr).toString());
  });
}
