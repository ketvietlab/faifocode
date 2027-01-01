import * as z from "zod/v4";
import { BrowserApiError } from "./errors.mjs";
import { normalizeParityContract } from "./parity-contract.mjs";

// The canonical browser.v0 wire contract. Every transport validates against
// these schemas through BrowserService.dispatch; engine adapters never see
// unvalidated parameters.

export const PROTOCOL_VERSION = "browser.v0";

export const LIMITS = Object.freeze({
  // Each session holds a browser context and an origin proxy; pages can start renderers.
  maxSessions: 8,
  maxBatchActions: 10,
  maxPages: 20,
  maxViewportSize: 4096,
  maxDeviceScaleFactor: 3,
  // The largest capture a session can make (4096 x 4096 CSS pixels at 3x). A PNG
  // claiming more is refused from its header, before it is decoded.
  maxRasterPixels: (4096 * 3) ** 2,
  defaultMaxNodes: 300,
  maxNodes: 1000,
  defaultMaxAriaChars: 20_000,
  maxAriaChars: 100_000,
  // A summary observation (the default) leaves out computed styles, clips node text and the
  // ARIA snapshot, and stops adding nodes at a byte budget; detail "full" returns everything.
  defaultSummaryNodes: 150,
  defaultSummaryAriaChars: 6_000,
  summaryNodeTextChars: 160,
  summaryMaxBytes: 32_000,
  maxViewScopeNodes: 4096,
  maxViewBaselineBytes: 256 * 1024,
  defaultViewDepth: 4,
  maxViewDepth: 32,
  defaultViewBytes: 8192,
  minViewBytes: 1024,
  maxViewBytes: 32_000,
  maxTimeoutMs: 120_000,
  defaultMaxFindings: 200,
  maxFindings: 1000,
  maxAllowedOrigins: 32,
  maxEvidenceContextBytes: 4096,
  // Page diagnostics (browser.logs, browser.network) keep a bounded buffer per page.
  maxLogEntries: 500,
  defaultLogEntries: 100,
  logTextChars: 2_000,
  logStackChars: 4_000,
  maxNetworkEntries: 1_000,
  defaultNetworkEntries: 100,
  networkPageBytes: 16 * 1024,
  // browser.inspect reads at most this many elements and fields per call.
  defaultInspectElements: 10,
  maxInspectElements: 50,
  maxInspectFields: 32,
  inspectMaxAttributes: 64,
  inspectAttributeChars: 500,
  inspectValueChars: 2_000,
  inspectTextChars: 1_000,
  maxExtractColumns: 16,
});

const isHttpUrl = (value) => {
  try {
    return ["http:", "https:"].includes(new URL(value).protocol);
  } catch {
    return false;
  }
};

// Playwright selector engines (text=, xpath=, role=, >> chains, internal:) are
// not part of the protocol. Only standard CSS selectors are accepted.
const ENGINE_SELECTOR = />>|^\s*[a-z_-]+\s*=|^\s*\/\/|^\s*\.\.|internal:/i;

const id = z.string().min(1).max(160);
const timeoutMs = z.number().int().positive().max(LIMITS.maxTimeoutMs);
const httpUrl = z.string().max(4096).refine(isHttpUrl, "must be an absolute http(s) URL");
const label = z.string().max(120);
const waitUntil = z.enum(["commit", "domcontentloaded", "load", "networkidle"]);
const cssSelector = z
  .string()
  .min(1)
  .max(512)
  .refine((value) => !ENGINE_SELECTOR.test(value), "must be a standard CSS selector");
const nodeTarget = z.object({ nodeRef: id }).strict();
const cellIndex = z.union([z.number().int().positive().max(100_000), z.string().min(1).max(200)]);
// A node of the latest snapshot, one element of a role and accessible name, or a table cell.
// The last two need no snapshot; they are looked up when the action runs.
const actionTarget = z.union([
  nodeTarget,
  z.object({
    role: z.string().regex(/^[a-z]{1,32}$/),
    name: z.string().max(500).optional(),
    exact: z.boolean().optional(),
    in: cssSelector.optional(),
  }).strict(),
  z.object({ cell: z.object({ row: cellIndex, column: cellIndex }).strict(), in: cssSelector.optional() }).strict(),
]);
const region = (minimumSize) =>
  z
    .object({
      x: z.number().nonnegative(),
      y: z.number().nonnegative(),
      width: minimumSize === "positive" ? z.number().positive() : z.number().nonnegative(),
      height: minimumSize === "positive" ? z.number().positive() : z.number().nonnegative(),
    })
    .strict();
const evidenceContext = z
  .record(z.string().max(64), z.union([z.string().max(512), z.number(), z.boolean(), z.null()]))
  .refine(
    (value) => Buffer.byteLength(JSON.stringify(value)) <= LIMITS.maxEvidenceContextBytes,
    `must serialize to at most ${LIMITS.maxEvidenceContextBytes} bytes`,
  );
const pageParams = { sessionId: id, pageId: id };

export const ACTION_SCHEMA = z.discriminatedUnion("type", [
  z.object({ type: z.literal("click"), target: actionTarget, timeoutMs: timeoutMs.optional() }).strict(),
  z.object({ type: z.literal("fill"), target: actionTarget, value: z.string().max(100_000).optional(), secret: z.string().min(1).max(64).optional(), timeoutMs: timeoutMs.optional() }).strict(),
  z.object({ type: z.literal("press"), target: actionTarget.optional(), key: z.string().min(1).max(64), timeoutMs: timeoutMs.optional() }).strict(),
  z.object({ type: z.literal("hover"), target: actionTarget, timeoutMs: timeoutMs.optional() }).strict(),
  z.object({ type: z.literal("check"), target: actionTarget, checked: z.boolean().optional(), timeoutMs: timeoutMs.optional() }).strict(),
  z.object({
    type: z.literal("select"),
    target: actionTarget,
    value: z.string().max(1000).optional(),
    values: z.array(z.string().max(1000)).max(100).optional(),
    timeoutMs: timeoutMs.optional(),
  }).strict(),
  // Key by key into the focused element, after clicking target when one is given.
  z.object({ type: z.literal("type"), target: actionTarget.optional(), text: z.string().min(1).max(5_000), timeoutMs: timeoutMs.optional() }).strict(),
  z.object({
    type: z.literal("scroll"),
    target: actionTarget.optional(),
    deltaX: z.number().min(-100_000).max(100_000).optional(),
    deltaY: z.number().min(-100_000).max(100_000).optional(),
    timeoutMs: timeoutMs.optional(),
  }).strict(),
  z.object({ type: z.literal("navigate"), url: httpUrl, waitUntil: waitUntil.optional(), timeoutMs: timeoutMs.optional() }).strict(),
  // Session history, as the browser's Back and Forward buttons.
  z.object({
    type: z.literal("history"),
    direction: z.enum(["back", "forward"]),
    waitUntil: waitUntil.optional(),
    timeoutMs: timeoutMs.optional(),
  }).strict(),
  z.object({ type: z.literal("reload"), ignoreCache: z.boolean().optional(), waitUntil: waitUntil.optional(), timeoutMs: timeoutMs.optional() }).strict(),
]);

export const LOG_LEVELS = ["error", "warning", "info", "log", "debug"];
export const LOG_KINDS = ["console", "pageerror", "unhandledrejection", "requestfailed", "http"];
const cursor = z.number().int().nonnegative();
const inspectField = z.union([
  z.enum(["attributes", "scroll", "value", "bounds", "text"]),
  z.string().regex(/^computedStyle:(?:--[A-Za-z0-9_-]{1,64}|[A-Za-z-]{1,64})$/, "computedStyle:<css property>"),
]);
const semanticKey = z.string().regex(/^[1-9]\d{0,15}$/);

const queryBounds = { cursor: id.optional(), maxBytes: z.number().int().min(LIMITS.minViewBytes).max(LIMITS.maxViewBytes).optional() };
const INSPECT_QUERY_SCHEMA = z.discriminatedUnion("type", [
  z.object({ type: z.literal("self"), key: semanticKey, version: id }).strict(),
  z.object({
    type: z.literal("find"),
    version: id,
    rootKey: semanticKey.optional(),
    role: z.string().regex(/^[a-z]{1,32}$/).optional(),
    name: z.string().min(1).max(500).optional(),
    exact: z.boolean().optional(),
    ...queryBounds,
  }).strict().refine(({ role, name }) => role !== undefined || name !== undefined, "find requires role or name"),
  z.object({
    type: z.literal("relations"),
    key: semanticKey,
    version: id,
    relation: z.enum(["parent", "children", "siblings", "path"]),
    ...queryBounds,
  }).strict(),
  z.object({
    type: z.literal("extract"),
    key: semanticKey,
    version: id,
    // A column header's text, or a 1-based column number.
    columns: z.array(z.union([z.string().min(1).max(160), z.number().int().positive().max(1000)])).min(1).max(LIMITS.maxExtractColumns),
    rows: z.number().int().positive().max(LIMITS.maxNodes).optional(),
    ...queryBounds,
  }).strict(),
]);
export const INSPECT_QUERIES = INSPECT_QUERY_SCHEMA.options.map((option) => option.shape.type.value);

const checkTarget = z.object({
  role: z.string().regex(/^[a-z]{1,32}$/),
  name: z.string().max(500).optional(),
  exact: z.boolean().optional(),
  in: cssSelector.optional(),
}).strict();
// Without immediate a check waits until it passes or the timeout ends.
const checkFields = { target: checkTarget, immediate: z.boolean().optional() };
const itemCount = z.number().int().nonnegative().max(100_000).optional();

export const WAIT_CONDITION_SCHEMA = z.discriminatedUnion("type", [
  z.object({ type: z.literal("load"), state: z.enum(["domcontentloaded", "load", "networkidle"]).optional() }).strict(),
  z.object({
    type: z.literal("text"),
    text: z.string().min(1).max(500),
    exact: z.boolean().optional(),
    state: z.enum(["attached", "detached", "visible", "hidden"]).optional(),
  }).strict(),
  z.object({ type: z.literal("url"), equals: httpUrl.optional(), startsWith: z.string().min(1).max(4096).optional() }).strict(),
  z.object({ type: z.literal("settled") }).strict(),
  z.object({ type: z.literal("element"), ...checkFields, present: z.boolean().optional() }).strict(),
  z.object({
    type: z.literal("state"),
    ...checkFields,
    state: z.enum(["enabled", "disabled", "checked", "unchecked", "expanded", "collapsed", "selected", "pressed"]),
  }).strict(),
  z.object({ type: z.literal("count"), ...checkFields, equals: itemCount, min: itemCount, max: itemCount }).strict().refine(
    ({ equals, min, max }) => equals === undefined ? min !== undefined || max !== undefined : min === undefined && max === undefined,
    "count takes equals, or min and max",
  ),
  // The text, or field value, of the one match differs from what was read before.
  z.object({ type: z.literal("change"), ...checkFields, from: z.string().max(500) }).strict(),
]);

export const VIEW_MODES = ["tree", "outline", "interactive", "subtree", "changes"];
const viewByteBudget = z.number().int().min(LIMITS.minViewBytes).max(LIMITS.maxViewBytes).optional();
const viewSchema = z.object({
  mode: z.enum(VIEW_MODES),
  depth: z.number().int().min(0).max(LIMITS.maxViewDepth).optional(),
  maxBytes: viewByteBudget,
  indent: z.boolean().optional(),
  cursor: id.optional(),
  rootKey: semanticKey.optional(),
  baseVersion: id.optional(),
}).strict().refine(
  ({ mode, cursor, rootKey, baseVersion }) => {
    if (mode === "subtree") return Boolean(cursor || (rootKey && baseVersion));
    if (mode === "changes") return rootKey === undefined && Boolean(cursor || baseVersion);
    return rootKey === undefined && baseVersion === undefined;
  },
  "A fresh subtree requires rootKey and baseVersion. A fresh changes view requires baseVersion only.",
);
const observationFields = {
  rootSelector: cssSelector.optional(),
  excludeSelector: cssSelector.optional(),
  maxNodes: z.number().int().positive().max(LIMITS.maxNodes).optional(),
  maxAriaChars: z.number().int().nonnegative().max(LIMITS.maxAriaChars).optional(),
  visibleOnly: z.boolean().optional(),
  includeScreenshot: z.boolean().optional(),
  label: label.optional(),
  view: viewSchema.optional(),
};
const compatibleObservation = ({ view, maxAriaChars, detail }) =>
  view === undefined || (maxAriaChars === undefined && detail === undefined);
const observationConflict = "view cannot be combined with detail or maxAriaChars";
const observeOptions = z.union([
  z.boolean(),
  z.object(observationFields).strict().refine(compatibleObservation, observationConflict),
]);
const loginName = z.string().regex(/^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$/, "letters, digits, dot, dash and underscore");

const comparePolicy = z.object({
  geometryTolerance: z.number().nonnegative().max(10_000).optional(),
  pixelThreshold: z.number().min(0).max(1).optional(),
  maxPixelMismatchRatio: z.number().min(0).max(1).optional(),
  styleProperties: z.array(z.string().max(64)).max(64).optional(),
  ignoredRegions: z.array(region("nonnegative")).max(64).optional(),
  rasterRegions: z.object({ reference: region("positive"), candidate: region("positive") }).strict().optional(),
  allowViewportWidthMismatch: z.boolean().optional(),
  pairRepeatedGroups: z.boolean().optional(),
  maxFindings: z.number().int().positive().max(LIMITS.maxFindings).optional(),
  includeMatching: z.boolean().optional(),
}).strict();

const evidenceRef = z.object({ snapshotId: id, captureId: id }).strict();
const comparisonOptions = {
  label: label.optional(),
  policy: comparePolicy.optional(),
  image: z.boolean().optional(),
  detail: z.enum(["summary", "full"]).optional(),
  maxBytes: viewByteBudget,
};
const parityIdentifier = z.string().min(1).max(64).regex(/^[A-Za-z0-9._-]+$/);
const parityComparison = z.object({
  version: z.literal(1),
  screen: parityIdentifier,
  referenceRevision: parityIdentifier,
  candidateRevision: parityIdentifier,
  state: parityIdentifier,
  rules: z.array(z.object({
    key: parityIdentifier,
    aspect: z.enum(["presence", "text"]),
    expect: z.enum(["required", "optional-extra", "review-rule", "exact", "variable"]),
  }).strict()).max(64).optional(),
  cursor: id.optional(),
}).strict().refine(({ cursor, ...contract }) => {
  try { normalizeParityContract(contract); return true; }
  catch (error) {
    if (error instanceof BrowserApiError && error.code === "INVALID_PARAMS") return false;
    throw error;
  }
}, "Parity rules must use compatible aspects and expectations and unique key/aspect pairs");

export const PARAMS = Object.freeze({
  "browser.capabilities": z.object({}).strict(),
  "browser.protocol.schema": z.object({}).strict(),
  "browser.session.create": z.object({
    viewport: z.object({
      width: z.number().int().min(1).max(LIMITS.maxViewportSize),
      height: z.number().int().min(1).max(LIMITS.maxViewportSize),
    }).strict().optional(),
    deviceScaleFactor: z.number().positive().max(LIMITS.maxDeviceScaleFactor).optional(),
    theme: z.enum(["light", "dark", "no-preference"]).optional(),
    locale: z.string().regex(/^[A-Za-z]{2,3}(?:-[A-Za-z0-9]{2,8})*$/).optional(),
    reducedMotion: z.enum(["reduce", "no-preference"]).optional(),
    allowedOrigins: z.array(z.string().min(1).max(512)).max(LIMITS.maxAllowedOrigins).optional(),
    evidenceContext: evidenceContext.optional(),
    // Start signed in with what browser.login.save stored under this name.
    login: loginName.optional(),
    httpBasicAuth: z.object({ secret: loginName }).strict().optional(),
  }).strict(),
  "browser.login.save": z.object({ sessionId: id, name: loginName }).strict(),
  "browser.login.list": z.object({}).strict(),
  "browser.login.forget": z.object({ name: loginName }).strict(),
  "browser.session.request": z.object({
    sessionId: id,
    url: httpUrl,
    method: z.enum(["GET", "POST", "PUT", "PATCH", "DELETE"]).optional(),
    headers: z.record(z.string().min(1).max(128), z.string().max(8192)).optional(),
    json: z.unknown().optional(),
    timeoutMs: timeoutMs.optional(),
  }).strict(),
  "browser.session.close": z.object({ sessionId: id }).strict(),
  "browser.pages": z.object({ sessionId: id }).strict(),
  "browser.open": z.object({
    sessionId: id,
    url: httpUrl,
    waitUntil: waitUntil.optional(),
    timeoutMs: timeoutMs.optional(),
    // Return a summary snapshot of the opened page, as browser.observe would.
    observe: observeOptions.optional(),
  }).strict(),
  "browser.page.close": z.object(pageParams).strict(),
  "browser.observe": z.object({
    ...pageParams,
    ...observationFields,
    detail: z.enum(["summary", "full"]).optional(),
    parity: z.literal(true).optional(),
  }).strict().refine(compatibleObservation, observationConflict).refine(
    ({ parity, includeScreenshot, detail, view, visibleOnly, maxNodes, maxAriaChars }) =>
      !parity || (includeScreenshot === true && (detail === undefined || detail === "summary") &&
        !view && !visibleOnly && maxNodes === undefined && maxAriaChars === undefined),
    "Parity requires includeScreenshot: true and summary detail without view, visibleOnly or custom limits",
  ),
  "browser.act": z.object({
    ...pageParams,
    expectedSnapshotId: id.optional(),
    // Exactly one of action or actions. Every node in actions comes from the one snapshot.
    action: ACTION_SCHEMA.optional(),
    actions: z.array(ACTION_SCHEMA).min(1).max(LIMITS.maxBatchActions).optional(),
    // Waited for after the actions, as browser.wait would.
    then: WAIT_CONDITION_SCHEMA.optional(),
    settle: z.boolean().optional(),
    observe: observeOptions.optional(),
  }).strict(),
  "browser.wait": z.object({
    ...pageParams,
    condition: WAIT_CONDITION_SCHEMA,
    timeoutMs: timeoutMs.optional(),
  }).strict(),
  "browser.capture": z.object({
    ...pageParams,
    label: label.optional(),
    // At most one of fullPage, selector and target (with expectedSnapshotId).
    fullPage: z.boolean().optional(),
    selector: cssSelector.optional(),
    target: nodeTarget.optional(),
    expectedSnapshotId: id.optional(),
    mask: z.array(cssSelector).max(32).optional(),
    annotate: z.array(z.object({ selector: cssSelector, label: label.optional() }).strict()).max(32).optional(),
    saveAs: z.string().min(1).max(4096).optional(),
    overwrite: z.boolean().optional(),
    // false: do not send the picture back, only where it is.
    image: z.boolean().optional(),
  }).strict(),
  "browser.logs": z.object({
    ...pageParams,
    since: cursor.optional(),
    detail: z.enum(["summary", "full"]).optional(),
    maxBytes: viewByteBudget,
    levels: z.array(z.enum(LOG_LEVELS)).min(1).max(LOG_LEVELS.length).optional(),
    kinds: z.array(z.enum(LOG_KINDS)).min(1).max(LOG_KINDS.length).optional(),
    limit: z.number().int().positive().max(LIMITS.maxLogEntries).optional(),
  }).strict(),
  "browser.network": z.object({
    ...pageParams,
    since: cursor.optional(),
    detail: z.enum(["summary", "full"]).optional(),
    urlContains: z.string().min(1).max(512).optional(),
    methods: z.array(z.string().regex(/^[A-Z]{1,16}$/)).min(1).max(16).optional(),
    resourceTypes: z.array(z.string().regex(/^[a-z]{1,32}$/)).min(1).max(16).optional(),
    failedOnly: z.boolean().optional(),
    limit: z.number().int().positive().max(LIMITS.maxNetworkEntries).optional(),
  }).strict(),
  "browser.inspect": z.object({
    ...pageParams,
    selector: cssSelector.optional(),
    target: nodeTarget.optional(),
    expectedSnapshotId: id.optional(),
    query: INSPECT_QUERY_SCHEMA.optional(),
    fields: z.array(inspectField).min(1).max(LIMITS.maxInspectFields).optional(),
    maxElements: z.number().int().positive().max(LIMITS.maxInspectElements).optional(),
    // Byte-bounded fields with continuation. Without it the reply is unchanged.
    compact: z.boolean().optional(),
    ...queryBounds,
  }).strict().refine(
    ({ query, selector, target, fields, maxElements, expectedSnapshotId, compact, cursor, maxBytes }) => query
      ? [selector, target, fields, maxElements, expectedSnapshotId, compact, cursor, maxBytes].every((value) => value === undefined)
      : Boolean(fields && ((selector === undefined) !== (target === undefined))) &&
        (compact === true || (cursor === undefined && maxBytes === undefined)),
    "Pass query alone, or fields and exactly one of selector or target. cursor and maxBytes need compact",
  ),
  "visual.compare": z.object({
    reference: evidenceRef,
    candidate: evidenceRef,
    ...comparisonOptions,
    parity: parityComparison.optional(),
  }).strict().refine(({ parity, image, detail, policy }) =>
    !parity || (image === false && detail === undefined && policy === undefined),
    "Parity requires image: false without detail or policy"),
  "visual.compare.native": z.object({
    reference: evidenceRef,
    candidate: z.object({
      path: z.string().min(1).max(4096),
      viewport: z.object({ width: z.number().int().positive().max(LIMITS.maxViewportSize),
                           height: z.number().int().positive().max(LIMITS.maxViewportSize) }).strict(),
      deviceScaleFactor: z.number().positive().max(LIMITS.maxDeviceScaleFactor),
      theme: z.enum(["light", "dark"]),
    }).strict(),
    ...comparisonOptions,
  }).strict(),
});

export const METHODS = Object.freeze(Object.keys(PARAMS));

export function parseParams(method, params) {
  const schema = Object.hasOwn(PARAMS, method) ? PARAMS[method] : null;
  if (!schema) throw new BrowserApiError("METHOD_NOT_FOUND", `Unknown method: ${String(method).slice(0, 100)}`);
  const parsed = schema.safeParse(params ?? {});
  if (!parsed.success) {
    throw new BrowserApiError("INVALID_PARAMS", `Invalid parameters for ${method}`, {
      issues: parsed.error.issues.slice(0, 20).map((issue) => ({
        path: issue.path.join("."),
        message: issue.message,
      })),
    });
  }
  return parsed.data;
}

export function protocolSchema() {
  return {
    protocolVersion: PROTOCOL_VERSION,
    limits: LIMITS,
    methods: Object.fromEntries(
      Object.entries(PARAMS).map(([method, schema]) => [
        method,
        { params: z.toJSONSchema(schema, { io: "input", unrepresentable: "any" }) },
      ]),
    ),
  };
}
