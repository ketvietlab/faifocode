// SPDX-License-Identifier: MPL-2.0
import { once } from "node:events";
import { readFile } from "node:fs/promises";
import { createServer } from "node:http";

const STYLES = new Map([["translation", "translated"], ["inset", "inset"], ["gap", "gap"], ["overflow", "overflow"]]);
const CASES = new Set(["clean", ...STYLES.keys(), "reordered", "swapped", "no-ids", "long-label", "changed-data"]);
const STATES = new Set(["populated", "restricted"]);

export function fixturePath(name, side, state) {
  if (!CASES.has(name) || !["reference", "candidate"].includes(side) || !STATES.has(state)) {
    throw new Error("Unknown design parity fixture path");
  }
  return `/contacts/${name}/${side}/${state}`;
}

function render(template, name, side, state) {
  const changed = side === "candidate";
  const order = changed && name === "reordered" ? [2, 1, 3, 4, 5, 6] : [1, 2, 3, 4, 5, 6];
  const rows = order.map((row) => {
    const action = changed && name === "swapped" && row <= 2 ? 3 - row : row;
    const hasIdentity = !changed || name !== "no-ids";
    const rowIdentity = hasIdentity ? ` data-canonical-id="row-${row}"` : "";
    const actionIdentity = hasIdentity ? ` data-canonical-id="edit-${action}"` : "";
    let label = state === "restricted" ? "View" : "Edit";
    if (name === "long-label" && row === 6) label = "Open the full contact details and communication preferences";
    if (name === "changed-data" && row === 6) label = changed ? "Open Contact B" : "Open Contact A";
    return `  <div data-fixture-row="${row}"${rowIdentity} data-design-component="ContactRow">
    <button type="button"${actionIdentity} data-design-component="ContactAction">${label}</button>
  </div>`;
  });
  return template.replace("@CLASS@", changed ? STYLES.get(name) ?? "" : "").replace("@ROWS@", rows.join("\n"));
}

export async function startParityFixture() {
  const template = await readFile(new URL("contacts.html", import.meta.url), "utf8");
  const server = createServer((request, response) => {
    const [slash, screen, name, side, state, ...rest] = request.url.split("/");
    if (request.method !== "GET" || slash !== "" || screen !== "contacts" || rest.length ||
        !CASES.has(name) || !["reference", "candidate"].includes(side) || !STATES.has(state)) {
      response.writeHead(404).end();
      return;
    }
    response.writeHead(200, { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-store" });
    response.end(render(template, name, side, state));
  });
  server.listen(0, "127.0.0.1");
  await once(server, "listening");
  return {
    origin: `http://127.0.0.1:${server.address().port}`,
    close: () => new Promise((resolve, reject) => server.close((error) => error ? reject(error) : resolve())),
  };
}
