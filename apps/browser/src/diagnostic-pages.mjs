import { BrowserApiError } from "./errors.mjs";
import { LIMITS } from "./protocol.mjs";
import { jsonBytes } from "./reply-size.mjs";

const prefix = (value, length) => value.slice(0, length).replace(/[\uD800-\uDBFF]$/u, "");

function fitText(value, byteBudget) {
  let low = 0;
  let high = value.length;
  while (low < high) {
    const middle = Math.ceil((low + high) / 2);
    if (jsonBytes(prefix(value, middle)) - 2 <= byteBudget) low = middle;
    else high = middle - 1;
  }
  return prefix(value, low);
}

function checkLogBudget(result, maxBytes) {
  if (jsonBytes(result) > maxBytes) {
    throw new BrowserApiError("INVALID_ARGUMENT", "Log response metadata exceeds maxBytes");
  }
  return result;
}

function pagePosition(matching, consumed, highWater) {
  const hasMore = consumed < matching.length;
  return { cursor: hasMore ? matching[consumed - 1].seq : highWater, hasMore };
}

function fullLogPage(matching, limit, metadata, highWater, maxBytes) {
  if (maxBytes === undefined) {
    const entries = matching.slice(0, limit);
    return { ...metadata, entries, ...pagePosition(matching, entries.length, highWater) };
  }
  let result = { ...metadata, entries: [], cursor: highWater, hasMore: false };
  for (const [index, entry] of matching.slice(0, limit).entries()) {
    const position = pagePosition(matching, index + 1, highWater);
    const next = { ...metadata, entries: [...result.entries, entry], ...position };
    if (jsonBytes(next) > maxBytes) {
      if (result.entries.length > 0) break;
      const abbreviated = { ...entry, text: "", truncated: true };
      const fields = [[abbreviated, "text", entry.text]];
      if (entry.source) {
        abbreviated.source = { ...entry.source, url: "" };
        fields.push([abbreviated.source, "url", entry.source.url]);
      }
      if (entry.stack !== undefined) {
        abbreviated.stack = "";
        fields.push([abbreviated, "stack", entry.stack]);
      }
      next.entries = [abbreviated];
      // Reserve space for each field. Any spare bytes increase the last field's allowance.
      for (const [index, [target, key, value]] of fields.entries()) {
        target[key] = fitText(value, Math.floor((maxBytes - jsonBytes(next)) / (fields.length - index)));
      }
      return checkLogBudget(next, maxBytes);
    }
    result = next;
  }
  return result;
}

export function logPage(matching, { detail, limit, maxBytes }, { highWater, ...metadata }) {
  if (detail === "full") {
    return fullLogPage(matching, limit, metadata, highWater, maxBytes);
  }

  maxBytes ??= LIMITS.defaultViewBytes;
  const groupIndexes = new Map();
  let groups = [];
  let result = { ...metadata, groups, cursor: highWater, hasMore: false };
  for (const [index, entry] of matching.slice(0, limit).entries()) {
    const { kind, level, text, seq, source, count } = entry;
    const key = JSON.stringify([kind, level, text]);
    const groupIndex = groupIndexes.get(key);
    let nextGroups = groupIndex === undefined
      ? [...groups, { kind, level, text, count, sample: { seq, source } }]
      : groups.with(groupIndex, { ...groups[groupIndex], count: groups[groupIndex].count + count });
    const position = pagePosition(matching, index + 1, highWater);
    const next = () => ({ ...metadata, groups: nextGroups, ...position });
    if (jsonBytes(next()) > maxBytes) {
      if (groups.length > 0) break;
      // Keep a sequence for a full-detail read, even if the first message or URL is huge.
      const abbreviated = { kind, level, text: "", count, sample: { seq }, truncated: true };
      nextGroups = [abbreviated];
      abbreviated.text = fitText(text, maxBytes - jsonBytes(next()));
    }
    result = checkLogBudget(next(), maxBytes);
    groupIndexes.set(key, groupIndex ?? groups.length);
    groups = nextGroups;
  }
  return result;
}

function increment(counts, key) {
  return { ...counts, [key]: (Object.hasOwn(counts, key) ? counts[key] : 0) + 1 };
}

export function networkPage(matching, { detail, limit }, { highWater, ...metadata }) {
  let result = {
    ...metadata, entries: [], cursor: highWater, hasMore: false,
    statistics: { byStatus: {}, byType: {} },
  };
  for (const [index, entry] of matching.slice(0, limit).entries()) {
    const position = pagePosition(matching, index + 1, highWater);
    const statistics = {
      byStatus: increment(result.statistics.byStatus, entry.status ?? (entry.failure ? "failed" : "unknown")),
      byType: increment(result.statistics.byType, entry.resourceType),
    };
    const next = { ...result, entries: [...result.entries, entry], ...position, statistics };
    if (jsonBytes(next) > LIMITS.networkPageBytes) {
      if (result.entries.length > 0) break;
      // Progress past the oversized record and let full detail recover its redacted fields.
      if (detail !== "full") {
        next.entries = [{ ...entry, method: prefix(entry.method, 64), url: prefix(entry.url, 512), truncated: true }];
      }
      result = next;
      break;
    }
    result = next;
  }
  return result;
}
