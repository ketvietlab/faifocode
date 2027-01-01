import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { BrowserApiError, assertApi } from "./errors.mjs";
import { isLoopbackHost } from "./origin-policy.mjs";

// What outlives a session, in one private folder of the user's:
//   logins/<name>.json  cookies and storage a session saved, to sign a later one in
//   secrets.json        passwords the user wrote there, each bound to one origin
// Tools report names, origins and dates, never contents. This keeps both out of the model's
// context; it is no boundary against a process that can read the user's files.

export const LOGIN_MAX_AGE_MS = 7 * 24 * 60 * 60 * 1000;
const HTTP_BASIC = "http-basic";

function basicOrigin(value) {
  // Accept a bare origin, optionally followed by a slash. Reject URL syntax
  // that WHATWG URL parsing would normalize away, such as an empty query.
  if (typeof value !== "string" || !/^https?:\/\/[^/?#@\\\s]+\/?$/i.test(value)) return null;
  try {
    const url = new URL(value);
    return url.protocol === "https:" || isLoopbackHost(url.hostname) ? url.origin : null;
  } catch {
    return null;
  }
}

export function defaultStateDir(env = process.env, platform = process.platform) {
  if (env.FAIFOCODE_BROWSER_STATE_DIR) return env.FAIFOCODE_BROWSER_STATE_DIR;
  if (platform === "darwin") return path.join(os.homedir(), "Library", "Application Support", "faifocode-browser");
  if (platform === "win32") {
    return path.join(env.LOCALAPPDATA || path.join(os.homedir(), "AppData", "Local"), "faifocode-browser");
  }
  return path.join(env.XDG_DATA_HOME || path.join(os.homedir(), ".local", "share"), "faifocode-browser");
}

// Cookies name a host, not an origin: keep one if the policy allows any origin of that host.
function allowsCookie(policy, cookie) {
  const host = cookie.domain.replace(/^\./, "");
  return policy.entries.some((entry) => {
    if (entry === "*") return true;
    if (entry === "loopback") return isLoopbackHost(host);
    const name = new URL(entry).hostname;
    return name === host || (cookie.domain.startsWith(".") && name.endsWith(`.${host}`));
  });
}

export function filterState(state, policy) {
  return {
    cookies: state.cookies.filter((cookie) => allowsCookie(policy, cookie)),
    origins: state.origins.filter((entry) => policy.allows(entry.origin)),
  };
}

const originsOf = (state) => [
  ...new Set([...state.origins.map((entry) => entry.origin), ...state.cookies.map((cookie) => cookie.domain)]),
];

export class LoginStore {
  constructor(directory = defaultStateDir()) {
    this.directory = path.resolve(directory);
  }

  file(name) {
    return path.join(this.directory, "logins", `${name}.json`);
  }

  async save(name, state) {
    assertApi(state.cookies.length + state.origins.length > 0, "LOGIN_EMPTY", "The session has no cookies or storage to save");
    const record = { version: 1, savedAt: new Date().toISOString(), state };
    await fs.mkdir(path.dirname(this.file(name)), { recursive: true, mode: 0o700 });
    const temporary = `${this.file(name)}.${process.pid}.tmp`;
    await fs.writeFile(temporary, JSON.stringify(record), { mode: 0o600 });
    await fs.rename(temporary, this.file(name));
    return { name, savedAt: record.savedAt, origins: originsOf(state) };
  }

  async read(name) {
    try {
      const record = JSON.parse(await fs.readFile(this.file(name), "utf8"));
      if (record.version === 1 && record.state) return record;
    } catch {
      // Reported below; a damaged file is as good as none.
    }
    return null;
  }

  async load(name) {
    const record = await this.read(name);
    assertApi(record, "LOGIN_NOT_FOUND", `No saved login is named ${name}; sign in and save it`);
    if (Date.now() - Date.parse(record.savedAt) > LOGIN_MAX_AGE_MS) {
      await this.forget(name);
      throw new BrowserApiError("LOGIN_EXPIRED", `The saved login ${name} is too old; sign in and save it again`);
    }
    return record.state;
  }

  async forget(name) {
    await fs.rm(this.file(name), { force: true });
  }

  async list() {
    const files = await fs.readdir(path.join(this.directory, "logins")).catch(() => []);
    const logins = [];
    for (const file of files.filter((entry) => entry.endsWith(".json")).sort()) {
      const name = file.slice(0, -".json".length);
      const record = await this.read(name);
      if (record) logins.push({ name, savedAt: record.savedAt, origins: originsOf(record.state) });
    }
    return logins;
  }

  async readSecrets() {
    const file = path.join(this.directory, "secrets.json");
    let handle;
    try {
      handle = await fs.open(file, fs.constants.O_RDONLY | (fs.constants.O_NONBLOCK ?? 0));
    } catch {
      return new Map();
    }
    try {
      const stat = await handle.stat();
      assertApi(stat.isFile(), "SECRETS_INVALID", "secrets.json must be a regular file");
      // Windows uses the profile folder's access list. Check the same open file we read.
      assertApi(
        process.platform === "win32" || (stat.mode & 0o077) === 0,
        "SECRETS_UNSAFE",
        "secrets.json is readable by others; make it private (chmod 600) first",
      );
      try {
        const parsed = JSON.parse(await handle.readFile("utf8"));
        if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) return new Map(Object.entries(parsed));
      } catch {
        // The parser's message quotes the file.
      }
      throw new BrowserApiError("SECRETS_INVALID", "secrets.json is not a JSON object");
    } finally {
      await handle.close();
    }
  }

  async secrets() {
    const secrets = new Map();
    for (const [name, entry] of await this.readSecrets()) {
      if (!entry || entry.type === HTTP_BASIC) continue;
      let origin = null;
      try {
        origin = new URL(entry.origin).origin;
      } catch {
        continue;
      }
      if (typeof entry.value === "string" && entry.value) secrets.set(name, { origin, value: entry.value });
    }
    return secrets;
  }

  async httpBasic(name, policy) {
    const entry = (await this.readSecrets()).get(name);
    assertApi(entry?.type === HTTP_BASIC, "SECRET_NOT_FOUND", "No HTTP Basic Auth secret matches the alias");
    const { username, password } = entry;
    const origin = basicOrigin(entry.origin);
    const validText = (value) => typeof value === "string" && value.length > 0 && value.isWellFormed() && !/[\p{Cc}]/u.test(value);
    assertApi(origin && validText(username) && !username.includes(":") && validText(password) && !Object.hasOwn(entry, "value"),
      "SECRET_INVALID", "HTTP Basic Auth requires a valid HTTPS or HTTP loopback origin and username and password");
    assertApi(policy.allows(origin), "SECRET_ORIGIN_MISMATCH", "The HTTP Basic Auth secret's origin is outside the session policy");
    return { origin, username, password };
  }

  async secretNames() {
    return [...(await this.secrets())].map(([name, { origin }]) => ({ name, origin }));
  }
}

// Fills a password field of the secret's own origin. Engine errors quote what they were asked
// to type, so none of their text is passed on.
export async function fillSecret(store, session, page, handle, name, options) {
  const secret = (await store.secrets()).get(name);
  assertApi(secret, "SECRET_NOT_FOUND", `No secret is named ${name}`);
  const origin = new URL(page.url()).origin;
  assertApi(
    origin === secret.origin,
    "SECRET_ORIGIN_MISMATCH",
    `The secret ${name} belongs to ${secret.origin}, not ${origin}`,
  );
  const isPassword = await handle.evaluate((element) => element.tagName === "INPUT" && element.type === "password");
  assertApi(isPassword, "SECRET_FIELD_REQUIRED", "A secret is only filled into a password field");
  session.filledSecrets.add(secret.value);
  try {
    await handle.fill(secret.value, options);
  } catch (error) {
    if (options.signal?.aborted) throw error;
    throw new BrowserApiError("ACTION_FAILED", "Filling the secret failed");
  }
}

// A page may show or log what was typed into it, so replies are cleared of filled secrets.
export function withoutSecrets(result, secrets) {
  const values = [...secrets].filter((value) => value.length >= 4);
  if (values.length === 0 || result === undefined) return result;
  return JSON.parse(JSON.stringify(result), (_, value) =>
    typeof value === "string" ? values.reduce((text, secret) => text.split(secret).join("[redacted]"), value) : value,
  );
}
