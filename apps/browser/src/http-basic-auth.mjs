// SPDX-License-Identifier: MPL-2.0
import { createRequire } from "node:module";
import { debuglog } from "node:util";
import { assertApi } from "./errors.mjs";
import { addressKind } from "./network-address.mjs";

const require = createRequire(import.meta.url);
const fenced = new WeakSet();

// Fixed, non-secret allowance for sending whole page strings to the worker.
export const BASIC_AUTH_TEXT_HEADROOM = 1_024;

const originOf = (value) => URL.canParse(value) ? new URL(value).origin : null;

export function requireSafeBasicTracing() {
  const { debug } = require("playwright-core/lib/utilsBundle");
  const inspector = process.env.PWDEBUG && process.env.PWDEBUG !== "0";
  assertApi(
    !inspector && !["api", "protocol"].some((name) => debug.enabled(`pw:${name}`)) &&
      !["http", "https"].some((name) => debuglog(name).enabled),
    "BASIC_AUTH_UNAVAILABLE", "HTTP Basic Auth requires browser and HTTP debug tracing to be off",
  );
}

export function fenceBasicChallenges(browser) {
  if (fenced.has(browser)) return;

  // Playwright 1.63 keeps its origin-scoped credentials per context and attaches
  // Fetch before a new target resumes (including popups and remote frames). Its
  // Chromium handler matches the request URL, but ignores the challenge source
  // and scheme. Fence those events before Playwright can supply credentials.
  const connection = browser._connection?.toImpl?.(browser)?._session?._connection;
  const transport = connection?._transport;
  const receive = transport?.onmessage;
  assertApi(typeof receive === "function" && connection._sessions instanceof Map,
    "BASIC_AUTH_UNAVAILABLE", "This Chromium adapter cannot fence HTTP Basic Auth challenges");
  transport.onmessage = (message) => {
    if (message.method === "Fetch.authRequired") {
      const { authChallenge, request, requestId } = message.params;
      const origin = originOf(request.url);
      if (authChallenge?.source !== "Server" || authChallenge.scheme?.toLowerCase() !== "basic" ||
          !origin || originOf(authChallenge.origin) !== origin) {
        const session = connection._sessions.get(message.sessionId);
        session?.send("Fetch.continueWithAuth", { requestId, authChallengeResponse: { response: "CancelAuth" } })
          .catch(() => {});
        return;
      }
    }
    return receive(message);
  };
  fenced.add(browser);
}

export function keepBasicInChromium(context) {
  // The cookie-sharing Node request client inherits BrowserContext credentials
  // by default, even though it never goes through Chromium's challenge fence.
  const client = context.request;
  const impl = client?._connection?.toImpl?.(client);
  assertApi(typeof impl?._defaultOptions === "function", "BASIC_AUTH_UNAVAILABLE",
    "This Chromium adapter cannot keep HTTP Basic Auth out of session requests");
  const options = impl._defaultOptions.bind(impl);
  impl._defaultOptions = () => ({ ...options(), httpCredentials: undefined });
}

// A cleartext secret for localhost is still local if the name resolves in an
// unexpected way. The API request path can tunnel HTTP through CONNECT.
export function basicAddressChecks(credentials) {
  const origin = credentials?.origin;
  if (!origin?.startsWith("http:")) return {};
  return {
    url: (url, address) => originOf(url) !== origin || addressKind(address) === "loopback",
    authority: (authority, address) => originOf(`http://${authority}`) !== origin || addressKind(address) === "loopback",
  };
}

export function basicRedactor({ username, password }, { short = true } = {}) {
  const pair = `${username}:${password}`;
  const token = Buffer.from(pair).toString("base64");
  const values = new Set([pair, username, password, token, token.replace(/=+$/, "")]);
  for (const value of [...values]) values.add(encodeURIComponent(value));
  // Use a single pass so the replacement cannot be matched by a short credential.
  const escape = (value) => value.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
  const parts = [...values].filter((value) => short || value.length >= 4).sort((a, b) => b.length - a.length).map(escape);
  const pattern = new RegExp(["\\[redacted\\]", ...parts].join("|"), "g");
  return (text) => text.replace(pattern, "[redacted]");
}

// Most protocol fields are worker-generated. Keep their identifiers, enum
// values and pagination tokens intact even if a credential overlaps one.
const wireFields = new Set(["sessionId", "pageId", "openerPageId", "snapshotId", "captureId", "nodeRef", "ref",
  "version", "baseVersion", "cursor", "nextCursor", "outcome", "status", "view", "type", "kind", "mode"]);
const pageFields = new Set(["url", "title", "contentType", "message", "text", "label", "name", "failure", "selector"]);

export function scrubBasicReply(value, redact, redactLong) {
  if (value === undefined) return value;
  return JSON.parse(JSON.stringify(value, (field, item) => {
    if (typeof item !== "string" || wireFields.has(field)) return item;
    return (pageFields.has(field) ? redact : redactLong)(item);
  }));
}
