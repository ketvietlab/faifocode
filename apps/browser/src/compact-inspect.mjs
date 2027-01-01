// SPDX-License-Identifier: MPL-2.0
import { randomUUID } from "node:crypto";
import { assertApi, BrowserApiError } from "./errors.mjs";
import { inspectHandle, inspectionOptions, inspectLocator } from "./inspection.mjs";
import { assertValidSelector } from "./observation.mjs";
import { LIMITS } from "./protocol.mjs";
import { jsonBytes } from "./reply-size.mjs";
import { buildRedactor, signature } from "./semantic-view.mjs";

// Fields of inspect within a byte budget, with continuation. Strings are read
// long, redacted whole and only then shortened, so no cut leaves part of a secret.
const readChars = 20_000;
const tiers = [
  { attributes: LIMITS.inspectAttributeChars, value: LIMITS.inspectValueChars, text: LIMITS.inspectTextChars },
  { attributes: 160, value: 160, text: 160 },
  { attributes: 40, value: 40, text: 40 },
];

function shorten(element, tier, redact) {
  let abbreviated = false;
  const cut = (value, length) => {
    if (typeof value !== "string") return value;
    const text = redact(value);
    if (text.length <= length) return text;
    abbreviated = true;
    return `${text.slice(0, length).replace(/[\ud800-\udbff]$/, "")}…`;
  };
  const each = (object, length) => Object.fromEntries(Object.entries(object).map(([key, value]) => [key, cut(value, length)]));
  const result = { ...element };
  if (result.id !== undefined) result.id = cut(result.id, tier.attributes);
  if (result.attributes) result.attributes = each(result.attributes, tier.attributes);
  if (result.computedStyle) result.computedStyle = each(result.computedStyle, tier.attributes);
  if (result.value !== undefined) result.value = cut(result.value, tier.value);
  if (result.values) result.values = result.values.map((value) => cut(value, tier.value));
  if (result.text !== undefined) result.text = cut(result.text, tier.text);
  if (abbreviated) result.abbreviated = true;
  return result;
}

export async function inspectCompact(service, record, {
  sessionId, pageId, selector, target, expectedSnapshotId, fields, maxElements, cursor, maxBytes = LIMITS.defaultViewBytes,
}) {
  const options = {
    ...inspectionOptions(fields, LIMITS.maxNodes),
    maxAttributeChars: readChars, maxValueChars: readChars, maxTextChars: readChars,
  };
  const { redactBasic } = record.semantic;
  let read;
  if (target) {
    const handle = service.requireFreshTarget(record, expectedSnapshotId, target.nodeRef);
    await service.verifyFingerprint(handle, record.fingerprints.get(target.nodeRef), target.nodeRef, record);
    read = await inspectHandle(handle, options, redactBasic);
  } else {
    await assertValidSelector(record.page, selector, "selector");
    const inspect = () => inspectLocator(record.page.locator(`css=${selector}`), options, redactBasic);
    read = await (record.cursor ? record.cursor.withoutCursor(inspect) : inspect());
  }
  const { redact } = await buildRedactor(record.page, service.filledSecrets, redactBasic);
  const perPage = maxElements ?? LIMITS.defaultInspectElements;
  const queryKey = signature([selector, target, expectedSnapshotId, fields, perPage, maxBytes]);
  const contentKey = signature([record.documentRevision, read]);
  const previous = record.inspectCursor;
  assertApi(cursor === undefined || (previous?.cursor === cursor && previous.queryKey === queryKey &&
    previous.contentKey === contentKey), "STALE_VIEW_CURSOR", "The cursor is obsolete or the inspected content changed. Inspect again.");
  const offset = cursor === undefined ? 0 : previous.offset;
  const next = `cursor-${randomUUID()}`;
  const header = {
    sessionId, pageId, ...(target ? { nodeRef: target.nodeRef } : { selector }), compact: true, matchCount: read.matchCount,
  };
  const build = (elements) => {
    const end = offset + elements.length;
    const more = end < read.elements.length;
    const reasons = [];
    if (read.truncated) reasons.push("scopeNodeLimit");
    if (elements.some((element) => element.abbreviated)) reasons.push("abbreviated");
    if (more) reasons.push(elements.length === perPage ? "maxElements" : "maxBytes");
    return { ...header, truncated: reasons.length > 0, reasons, elements, ...(more && { nextCursor: next }) };
  };
  const elements = [];
  for (const element of read.elements.slice(offset, offset + perPage)) {
    // Only the first element of a page may be shortened further to make progress.
    const accepted = (elements.length ? tiers.slice(0, 1) : tiers)
      .map((tier) => shorten(element, tier, redact))
      .find((candidate) => jsonBytes(build([...elements, candidate])) <= maxBytes);
    if (!accepted) break;
    elements.push(accepted);
  }
  const result = build(elements);
  if ((!elements.length && read.elements.length > offset) || jsonBytes(result) > maxBytes) {
    throw new BrowserApiError("VIEW_BUDGET_TOO_SMALL", "The next element cannot fit. Increase maxBytes or ask for fewer fields.");
  }
  if (result.nextCursor) record.inspectCursor = { cursor: next, queryKey, contentKey, offset: offset + elements.length };
  return result;
}
