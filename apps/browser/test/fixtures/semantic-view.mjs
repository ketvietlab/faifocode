// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import fs from "node:fs/promises";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import { BrowserService } from "../../src/browser-service.mjs";
import { startSite } from "./semantic-baseline/site.mjs";

export async function setup(t, markup) {
  const fixture = markup === undefined ? await startSite() : await serve(markup);
  const artifactsDir = await fs.mkdtemp(path.join(os.tmpdir(), "semantic-view-"));
  const service = new BrowserService({ artifactsDir });
  t.after(async () => {
    await service.close();
    await fixture.close();
    await fs.rm(artifactsDir, { recursive: true, force: true });
  });
  const { sessionId } = await service.dispatch("browser.session.create", { allowedOrigins: [fixture.origin] });
  const call = (method, args = {}) => service.dispatch(`browser.${method}`, { sessionId, ...args });
  async function open(url = "/", options = {}) {
    const result = await call("open", { url: `${fixture.origin}${url}`, ...options });
    const { pageId } = result;
    return {
      result,
      pageId,
      record: service.getPage(service.getSession(sessionId), pageId),
      observe: (view = { mode: "tree" }, options = {}) => call("observe", { pageId, view, ...options }),
      legacy: (options = {}) => call("observe", { pageId, ...options }),
      act: (args) => call("act", { pageId, settle: false, ...args }),
    };
  }
  return { service, open, call, sessionId, ...fixture };
}

async function serve(markup) {
  const server = http.createServer((request, response) => {
    response.setHeader("content-type", "text/html; charset=utf-8");
    response.end(`<!doctype html><title>Tree fixture</title>${markup}`);
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  return {
    origin: `http://127.0.0.1:${server.address().port}`,
    close: () => new Promise((resolve) => server.close(resolve)),
  };
}

export const nodes = (text = "") => text.split("\n").filter(Boolean).map((line) => {
  const match = /^\s*(\d+)(?:<(\d+))? (?:\[([^\]]+)\] )?([a-z]+)(.*)$/.exec(line);
  assert.ok(match, line);
  const [, id, parent, ref, role, description] = match;
  return { id, parent: parent ?? null, ref, role, description };
});
export const edges = (text) => nodes(text).map(({ id, parent }) => [id, parent]);
