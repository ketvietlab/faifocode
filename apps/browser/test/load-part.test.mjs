// The server starts without what only a browser session needs, and loads it at the first one.
import assert from "node:assert/strict";
import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { BrowserService } from "../src/browser-service.mjs";
import { loadPart } from "../src/load-part.mjs";

const appRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const RUN = "faifocode-browser-run-";

// A copy of the server whose Playwright and origin proxy can be taken away and put back.
async function serverCopy(t) {
  const root = await fs.mkdtemp(path.join(os.tmpdir(), "fbl-test-"));
  t.after(() => fs.rm(root, { recursive: true, force: true, maxRetries: 5 }));
  const modules = path.join(root, "app/node_modules");
  await fs.cp(path.join(appRoot, "src"), path.join(root, "app/src"), { recursive: true });
  for (const name of ["@modelcontextprotocol", "zod", "pixelmatch", "pngjs", "playwright-core"]) {
    await fs.cp(path.join(appRoot, "node_modules", name), path.join(modules, name), { recursive: true });
  }
  const temp = path.join(root, "tmp");
  await fs.mkdir(temp);
  const parts = {
    playwright: path.join(modules, "playwright-core/index.mjs"),
    proxy: path.join(root, "app/src/origin-proxy.mjs"),
  };
  return {
    temp,
    entry: path.join(root, "app/src/mcp.mjs"),
    remove: (part) => fs.rename(parts[part], `${parts[part]}.away`),
    restore: (part) => fs.rename(`${parts[part]}.away`, parts[part]),
  };
}

async function connect(t, { entry, temp }) {
  const client = new Client({ name: "browser-load-part-test", version: "0.1.0" });
  t.after(() => client.close());
  await client.connect(new StdioClientTransport({
    command: process.execPath,
    args: [entry],
    env: {
      ...process.env, TMPDIR: temp, TEMP: temp, TMP: temp,
      FAIFOCODE_BROWSER_ARTIFACTS: path.join(temp, "artifacts"),
      // The test expects a denied site, whatever the machine running it allows.
      FAIFOCODE_BROWSER_ALLOWED_ORIGINS: "loopback",
    },
    stderr: "pipe",
  }));
  return client;
}

const create = (client) => client.callTool({ name: "browser_create_session", arguments: { viewport: { width: 400, height: 300 } } });
const runs = async (temp) => (await fs.readdir(temp)).filter((name) => name.startsWith(RUN));

test("a server needs Playwright and the origin proxy only for a session, and says when one is missing", async (t) => {
  const copy = await serverCopy(t);
  await copy.remove("playwright");
  await copy.remove("proxy");
  const client = await connect(t, copy);
  assert.equal((await client.listTools()).tools.length, 17);
  assert.equal((await client.callTool({ name: "browser_capabilities", arguments: {} })).isError, undefined);

  // Without the proxy nothing would hold a session to its origins: no browser starts.
  for (const [part, name] of [["proxy", "the origin proxy"], ["playwright", "Playwright"]]) {
    const { isError, structuredContent: error } = await create(client);
    assert.equal(isError, true);
    assert.equal(error.code, "BROWSER_UNAVAILABLE");
    assert.deepEqual(error.data, { reason: "load" });
    assert.ok(error.message.startsWith(`The browser server could not load ${name}: `), error.message);
    assert.deepEqual(await runs(copy.temp), []);
    await copy.restore(part);
  }

  // The same server works once the parts are back, and two first calls share one browser.
  const created = await Promise.all([create(client), create(client)]);
  for (const { isError, structuredContent } of created) assert.equal(isError, undefined, JSON.stringify(structuredContent));
  assert.notEqual(created[0].structuredContent.sessionId, created[1].structuredContent.sessionId);
  assert.equal((await runs(copy.temp)).length, 1);

  const { sessionId } = created[0].structuredContent;
  const denied = await client.callTool({ name: "browser_open", arguments: { sessionId, url: "https://example.com/" } });
  assert.equal(denied.structuredContent.code, "NAVIGATION_DENIED");
  const closed = await client.callTool({ name: "browser_close_all_sessions", arguments: {} });
  assert.equal(closed.structuredContent.sessionIds.length, 2);
});

test("sessions asked for at once start one browser", async (t) => {
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "fbl-artifacts-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  let launches = 0;
  const launchEngine = service.launchEngine.bind(service);
  service.launchEngine = () => {
    launches += 1;
    return launchEngine();
  };
  const created = await Promise.all([service.createSession(), service.createSession(), service.createSession()]);
  assert.equal(new Set(created.map(({ sessionId }) => sessionId)).size, 3);
  assert.equal(launches, 1);
});

test("a part that fails to load names itself and shows one line without secrets", async () => {
  await assert.rejects(
    loadPart("Example", () => Promise.reject(new Error("No file at https://a.test/x?token=abc\n    at stack"))),
    (error) => {
      assert.equal(error.code, "BROWSER_UNAVAILABLE");
      assert.equal(error.message, "The browser server could not load Example: No file at https://a.test/x?token=redacted");
      return true;
    },
  );
});
