const SENSITIVE_PARAM =
  /token|key|secret|pass|auth|code|session|sid|sig|jwt|state|nonce|otp|ticket|cred|saml|assertion/i;
const OPAQUE_PATH_SEGMENT = /^[A-Za-z0-9_\-.~%]{32,}$/;
const RECORD_ID = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;
const LOOPBACK = /^(localhost|\[::1\]|127(\.\d{1,3}){3})$/;

// Development origins the user named in the host policy. Record ids in their paths, and in
// loopback ones, stay readable: a test has to tell one order from another. Only the host
// sets these; no tool input reaches them.
const developmentOrigins = new Set();

export function addDevelopmentOrigins(entries) {
  for (const entry of entries) if (entry !== "*" && entry !== "loopback") developmentOrigins.add(entry);
}

const readsRecordIds = (url) =>
  LOOPBACK.test(url.hostname) || developmentOrigins.has(url.origin.replace(/^ws/, "http"));

const URL_IN_TEXT = /\b(?:https?|wss?):\/\/[^\s"'<>`]+/gi;

export function safeUrl(value) {
  try {
    const url = new URL(value);
    url.username = "";
    url.password = "";
    url.hash = "";
    for (const key of new Set(url.searchParams.keys())) {
      if (SENSITIVE_PARAM.test(key)) url.searchParams.set(key, "redacted");
    }
    if (["http:", "https:", "ws:", "wss:"].includes(url.protocol)) {
      const keepIds = readsRecordIds(url);
      url.pathname = url.pathname
        .split("/")
        .map((segment) =>
          OPAQUE_PATH_SEGMENT.test(segment) && !(keepIds && RECORD_ID.test(segment)) ? "redacted" : segment,
        )
        .join("/");
    }
    return url.toString();
  } catch {
    return "[invalid URL]";
  }
}

export function redactText(text, maxLength = 500) {
  return String(text ?? "").replace(URL_IN_TEXT, (match) => safeUrl(match)).slice(0, maxLength);
}
