import { createHash, randomUUID } from "node:crypto";
import { assertApi, BrowserApiError } from "./errors.mjs";
import { assertValidSelector, collectSecretValues, disposeHandles, redactSecrets } from "./observation.mjs";
import { LIMITS } from "./protocol.mjs";
import { BASIC_AUTH_TEXT_HEADROOM } from "./http-basic-auth.mjs";
import { safeUrl, redactText } from "./redaction.mjs";
import { jsonBytes } from "./reply-size.mjs";
import { acquireSemanticAllocator, ALLOCATOR_FACTORY, collectSemantic, installSemanticAllocator } from "./semantic-collection.mjs";
import { baselineNodes, diffSemanticTrees } from "./semantic-delta.mjs";
import { baselineContentLimit, completeTreeBytes, renderSemanticView } from "./semantic-render.mjs";

const stale = () => new BrowserApiError("STALE_VIEW", "The semantic view no longer matches this document and scope. Read a fresh tree.");
const release = (handle) => handle?.dispose().catch(() => {});
export const signature = (value) => createHash("sha256").update(JSON.stringify(value)).digest("hex");
const same = (left, right) => JSON.stringify(left) === JSON.stringify(right);
const newVersion = (scope) => {
  if (scope.rootKey !== null) return `v-subtree-${randomUUID()}`;
  const scoped = scope.rootSelector !== "body" || scope.excludeSelector !== null || scope.visibleOnly;
  return `v-${scoped ? "scoped-" : ""}${randomUUID()}`;
};
const cells = new Set(["cell", "gridcell", "rowheader", "columnheader"]);
const states = new Set([
  "enabled", "disabled", "checked", "mixed", "expanded", "collapsed", "selected", "pressed", "current",
  "required", "readonly", "invalid", "focused",
]);

export async function buildRedactor(page, secretValues, redactBasic) {
  const fieldSecrets = await collectSecretValues(page);
  const secretCount = secretValues.size;
  const secrets = [...new Set([...fieldSecrets, ...secretValues])].sort((a, b) => b.length - a.length);
  const redact = (value) => redactText(redactSecrets(redactBasic?.(value) ?? value, secrets), Number.MAX_SAFE_INTEGER);
  return { redact, secretCount };
}

export async function prepareSemanticContext(context) {
  const name = `${ALLOCATOR_FACTORY}_${randomUUID()}`;
  try {
    await context.addInitScript(installSemanticAllocator, name);
    return name;
  } catch {
    return null;
  }
}

function indexCollection(data) {
  const indices = new Map();
  const rowCells = new Map();
  for (const [index, node] of data.metadata.entries()) {
    const valid = Number.isSafeInteger(node.id) && node.id > 0 && !indices.has(node.id) &&
      (node.parentId === null || indices.has(node.parentId)) && /^[a-z]+$/.test(node.role) &&
      node.states.every((state) => states.has(state));
    assertApi(valid, "INCONSISTENT_VIEW", "The collector returned an inconsistent semantic tree");
    indices.set(node.id, index);
    if (cells.has(node.role)) {
      const parent = data.metadata[indices.get(node.parentId)];
      if (parent?.role === "row") {
        if (!rowCells.has(parent.id)) rowCells.set(parent.id, []);
        rowCells.get(parent.id).push(node);
      }
    }
  }
  return { ...data, indices, rowCells };
}

export function targetSignature(collection, id) {
  const target = collection.metadata[collection.indices.get(id)];
  if (!target?.actionable) return null;
  const path = [];
  for (let node = target; node; node = collection.metadata[collection.indices.get(node.parentId)]) {
    const rowCells = collection.rowCells.get(node.id) ?? [];
    if (node.abbreviated || rowCells.some((cell) => cell.abbreviated)) return null;
    path.push([node.id, node.parentId, node.tag, node.role, node.name, node.label, node.outerParentId,
      node.states.filter((state) => state !== "focused"), rowCells.map((cell) => [cell.id, cell.role, cell.label])]);
  }
  return signature(path);
}

export async function extractElements(collection, data, ids) {
  const selected = await collection.evaluateHandle(({ captured }, targets) => {
    const elements = { __proto__: null };
    for (const { id, index } of targets) elements[id] = captured[index].element;
    return elements;
  }, ids.map((id) => ({ id, index: data.indices.get(id) })));
  try {
    const handles = await selected.getProperties();
    if (handles.size === ids.length && ids.every((id) => handles.get(String(id))?.asElement())) return handles;
    await disposeHandles(handles);
    throw new BrowserApiError("INCONSISTENT_VIEW", "A collected target did not resolve to its original element");
  } finally {
    await release(selected);
  }
}

export async function collectionData(collection) {
  return indexCollection(await collection.evaluate(({ metadata, overflow, visibleNodeCount, foundRoot }) => ({
    metadata, overflow, visibleNodeCount, foundRoot,
  })));
}

// What a reader may see of a collection: redacted text, and no claim that a node
// without a verifiable ref is enabled.
export function redactNodes(data, redact, extraReadChars = 0) {
  const text = (value) => {
    const redacted = redact(value);
    return extraReadChars ? redacted.slice(0, 1024).replace(/[\ud800-\udbff]$/, "") : redacted;
  };
  const fingerprints = new Map();
  const nodes = data.metadata.map((node) => {
    const fingerprint = targetSignature(data, node.id);
    if (fingerprint !== null) fingerprints.set(node.id, fingerprint);
    const actionable = fingerprint !== null;
    return { ...node, name: text(node.name), label: text(node.label), actionable,
      states: actionable ? node.states : node.states.filter((state) => state !== "enabled") };
  });
  return { nodes, fingerprints };
}

function configuration(request, previous) {
  const { view } = request;
  const scope = {
    rootSelector: request.rootSelector ?? previous?.scope.rootSelector ?? "body",
    excludeSelector: request.excludeSelector ?? previous?.scope.excludeSelector ?? null,
    visibleOnly: request.visibleOnly ?? previous?.scope.visibleOnly ?? false,
    rootKey: previous?.scope.rootKey ?? null,
  };
  const options = {
    mode: view.mode,
    depth: view.depth ?? previous?.options?.depth ?? LIMITS.defaultViewDepth,
    maxBytes: view.maxBytes ?? previous?.options?.maxBytes ?? LIMITS.defaultViewBytes,
    indent: view.indent ?? previous?.options?.indent ?? false,
    maxNodes: request.maxNodes ?? previous?.options?.maxNodes ?? LIMITS.defaultSummaryNodes,
  };
  return { scope, options };
}

function prepareBaseline(nodes, options, scope, version, overflow) {
  const reason = overflow ? "scopeNodeLimit" : baselineContentLimit(nodes, options.depth);
  const baseline = { scope, options, version, ready: false, reason, nodes: reason ? null : baselineNodes(nodes) };
  if (baseline.nodes && jsonBytes(baseline) > LIMITS.maxViewBaselineBytes) {
    baseline.nodes = null;
    baseline.reason = "baselineByteLimit";
  }
  return baseline;
}

function renderChanges(baseline, candidate, options, snapshotId) {
  if (!baseline) return { reason: "missingBaseline" };
  if (options.baseVersion !== baseline.version) return { reason: "baseVersionMismatch" };
  if (!same(baseline.scope, candidate.scope) || baseline.options.depth !== candidate.options.depth) {
    return { reason: "scopeChanged" };
  }
  if (!baseline.ready) return { reason: baseline.reason ?? "incompleteBaseline" };
  if (candidate.reason) return { reason: candidate.reason };
  const delta = diffSemanticTrees(baseline.nodes, candidate.nodes);
  if (!delta) return { reason: "inconsistentGraph" };
  const meta = { mode: "changes", baseVersion: baseline.version, version: candidate.version, snapshotId, baseReady: true };
  if (Object.values(delta).every((items) => !items.length)) {
    return { view: { ...meta, status: "unchanged" }, targets: [] };
  }
  const changed = new Set([...delta.insert, ...delta.move, ...delta.update].map(({ id }) => id));
  const targets = candidate.nodes.filter(({ id, actionable }) => changed.has(id) && actionable)
    .map(({ id }, index) => ({ id: Number(id), ref: `${snapshotId}:n${index + 1}` }));
  if (targets.length > LIMITS.maxNodes) return { reason: "deltaTooLarge" };
  const view = { ...meta, status: "delta", delta };
  if (targets.length) view.refs = Object.fromEntries(targets.map(({ id, ref }) => [id, ref]));
  return jsonBytes(view) <= options.maxBytes ? { view, targets } : { reason: "deltaTooLarge" };
}

// One redacted baseline (pending or complete) and one continuation chain per
// page. ElementHandles stay in the ordinary snapshot store.
export class SemanticView {
  constructor(page, factory, redactBasic) {
    this.page = page;
    this.redactBasic = redactBasic;
    this.extraReadChars = redactBasic ? BASIC_AUTH_TEXT_HEADROOM : 0;
    this.factory = factory;
    this.epoch = 0;
    this.allocator = null;
    this.latest = null;
    this.baseline = null;
    this.resetScope = null;
    this.queryCursor = null;
  }

  clear({ preserveScope = false } = {}) {
    const allocator = this.allocator;
    // Remember only the selectors and limits for a reset on a new document.
    // A subtree's element key has no meaning across document generations.
    if (preserveScope && this.baseline?.scope.rootKey === null) {
      const { scope, options, version } = this.baseline;
      this.resetScope = { scope, options, version };
    } else if (!preserveScope) this.resetScope = null;
    this.allocator = null;
    this.latest = null;
    this.baseline = null;
    this.queryCursor = null;
    this.epoch++;
    return release(allocator);
  }

  check(epoch, signal) {
    signal.throwIfAborted();
    if (epoch !== this.epoch || this.page.isClosed()) throw stale();
  }

  async getAllocator(epoch, signal) {
    this.check(epoch, signal);
    if (this.allocator) return this.allocator;
    const handle = this.factory && await this.page.evaluateHandle(acquireSemanticAllocator, this.factory).catch(() => null);
    assertApi(handle, "SEMANTIC_VIEW_UNAVAILABLE", "The document's semantic allocator could not be initialized. Try a fresh document or the legacy observation.");
    try {
      this.check(epoch, signal);
      this.allocator = handle;
      return handle;
    } catch (error) {
      await release(handle);
      throw error;
    }
  }

  async forgetLostAllocator(allocator) {
    if (this.allocator !== allocator) return;
    const alive = await allocator.evaluate((value) => typeof value === "function").catch(() => false);
    if (!alive && this.allocator === allocator) await this.clear({ preserveScope: true });
  }

  collectionOptions(allocator, scope) {
    return { allocate: allocator, scope, limit: LIMITS.maxViewScopeNodes, extraReadChars: this.extraReadChars };
  }

  async collect(allocator, scope, targets = []) {
    try {
      const result = await this.page.evaluate(collectSemantic, {
        ...this.collectionOptions(allocator, scope), targets, metadataOnly: true,
      });
      return indexCollection(result);
    } catch (error) {
      await this.forgetLostAllocator(allocator);
      throw error;
    }
  }

  async verify(handle, semantic, signal) {
    const { epoch, id, scope, fingerprint } = semantic;
    this.check(epoch, signal);
    if (!this.allocator) throw stale();
    const current = await this.collect(this.allocator, scope, [{ id, element: handle }]).catch(() => null);
    this.check(epoch, signal);
    assertApi(current?.targetsMatch && targetSignature(current, id) === fingerprint,
      "NODE_CHANGED", "The target element or its semantic context changed after observation.");
  }

  async confirm(read, signal) {
    const { epoch, next, handles, fingerprints, overflow } = read;
    this.check(epoch, signal);
    const targets = [...handles].map(([ref, element]) => ({ id: fingerprints.get(ref).semantic.id, element }));
    const current = await this.collect(this.allocator, next.scope, targets);
    this.check(epoch, signal);
    assertApi(current.targetsMatch && signature(current.metadata) === next.signature && current.overflow === overflow,
    "INCONSISTENT_VIEW", "The page changed while binding refs. Read a fresh tree.");
  }

  async resolveSelf(query, { snapshotId, existing, handleCount, signal, secretValues }) {
    const { epoch, latest, allocator } = this;
    const id = Number(query.key);
    this.check(epoch, signal);
    assertApi(allocator && latest?.snapshotId === snapshotId && latest.version === query.version && latest.keys.has(id),
      "STALE_VIEW", "The key must come from the current semantic view and snapshot.");
    const { scope } = latest;
    let collection, extracted;
    try {
      collection = await this.page.evaluateHandle(collectSemantic, this.collectionOptions(allocator, scope));
      const data = await collectionData(collection);
      this.check(epoch, signal);
      assertApi(data.foundRoot && data.indices.has(id) && data.overflow === latest.overflow &&
        signature(data.metadata) === latest.signature, "STALE_VIEW", "The semantic scope changed. Read a fresh view.");
      const fingerprint = targetSignature(data, id);
      if (fingerprint === null) return { epoch, actionable: false };
      assertApi(existing || handleCount < LIMITS.maxNodes, "VIEW_HANDLE_LIMIT",
        "The snapshot already holds the maximum number of actionable refs. Read a fresh subtree.");
      if (!existing) extracted = await extractElements(collection, data, [id]);
      const element = existing?.element ?? extracted.get(query.key);
      const names = existing ? null : await buildRedactor(this.page, secretValues, this.redactBasic);
      const current = await this.collect(allocator, scope, [{ id, element }]);
      this.check(epoch, signal);
      assertApi(current.targetsMatch && current.overflow === latest.overflow && signature(current.metadata) === latest.signature &&
        targetSignature(current, id) === fingerprint, "STALE_VIEW", "The element changed while resolving its key. Read a fresh view.");
      const nodeRef = existing?.ref ?? `${snapshotId}:self-n${id}`;
      if (existing) return { epoch, actionable: true, nodeRef };
      extracted.delete(query.key);
      const { role, name, tag } = data.metadata[data.indices.get(id)];
      return { epoch, actionable: true, nodeRef, element, secretCount: names.secretCount,
        fingerprint: { role, tag, name: names.redact(name), semantic: { id, epoch, scope, fingerprint } } };
    } catch (error) {
      await this.forgetLostAllocator(allocator);
      throw error;
    } finally {
      await Promise.all([release(collection), extracted && disposeHandles(extracted)]);
    }
  }

  async read(request, { snapshotId, signal, secretValues }) {
    const context = { snapshotId, signal, secretValues };
    const epoch = this.epoch;
    const baseline = this.baseline;
    try {
      return await this.readOnce(request, context);
    } catch (error) {
      const { view } = request;
      if (this.epoch === epoch || signal.aborted || view.mode !== "changes" || view.cursor) throw error;
      if (view.baseVersion.startsWith("v-subtree-")) throw stale();
      // The lost allocator retired all IDs. Preserve the requested CSS scope
      // and limits when taking a fresh tree in the new generation.
      const { scope, options } = configuration(request, baseline);
      return this.readOnce({ ...scope, ...request, maxNodes: options.maxNodes, view: { ...options, ...view } }, context);
    }
  }

  async readOnce(request, { snapshotId, signal, secretValues }) {
    const { view } = request;
    const epoch = this.epoch;
    const previous = this.latest;
    const continuation = view.cursor !== undefined;
    const subtree = view.mode === "subtree";
    const changes = view.mode === "changes";
    const baseScope = this.baseline?.version === view.baseVersion ? this.baseline :
      this.resetScope?.version === view.baseVersion ? this.resetScope : null;
    const inherited = continuation ? previous : changes ? baseScope : subtree && previous ? { scope: previous.scope } : null;
    const { scope, options } = configuration(request, inherited);
    if (changes && !continuation) {
      if (view.baseVersion.startsWith("v-subtree-") && !baseScope) throw stale();
      if (view.baseVersion.startsWith("v-scoped-") && !baseScope && request.rootSelector === undefined) {
        throw new BrowserApiError("STALE_VIEW", "The old scope is unavailable. Read a fresh tree using the intended selectors.");
      }
    }
    if (continuation) {
      assertApi(previous?.cursor && previous.cursor === view.cursor && same(previous.scope, scope) &&
        same(previous.options, options) && (view.rootKey === undefined || Number(view.rootKey) === scope.rootKey) &&
        (view.baseVersion === undefined || view.baseVersion === previous.baseVersion),
      "STALE_VIEW_CURSOR", "The cursor is obsolete or belongs to another view. Read a fresh tree.");
    } else if (subtree) {
      assertApi(previous?.version === view.baseVersion && previous.keys.has(Number(view.rootKey)) && same(previous.scope, scope),
        "STALE_VIEW", "The subtree root must come from the current view in the same scope.");
    }
    await assertValidSelector(this.page, scope.rootSelector, "rootSelector");
    if (scope.excludeSelector !== null) await assertValidSelector(this.page, scope.excludeSelector, "excludeSelector");
    const allocator = await this.getAllocator(epoch, signal);
    if (subtree && !continuation) {
      const current = await this.collect(allocator, previous.scope);
      if (signature(current.metadata) !== previous.signature) throw stale();
      scope.rootKey = Number(view.rootKey);
    }

    let collection, extracted;
    const handles = new Map();
    const fingerprints = new Map();
    try {
      const scopeOptions = this.collectionOptions(allocator, scope);
      collection = await this.page.evaluateHandle(collectSemantic, scopeOptions);
      const data = await collectionData(collection);
      this.check(epoch, signal);
      const digest = signature(data.metadata);
      if (continuation && (digest !== previous.signature || data.overflow || !data.foundRoot)) {
        this.latest = null;
        throw stale();
      }
      assertApi(data.foundRoot, scope.rootKey !== null ? "STALE_VIEW" : "OBSERVATION_ROOT_NOT_FOUND",
        "Observation root was not found. Select a current scope.");
      const { redact, secretCount } = await buildRedactor(this.page, secretValues, this.redactBasic);
      const { nodes, fingerprints: targetFingerprints } = redactNodes(data, redact, this.extraReadChars);
      const version = continuation ? previous.version : newVersion(scope);
      const contentLimited = data.metadata.some((node) => node.abbreviated);
      const canSeed = !["outline", "interactive"].includes(view.mode);
      let baseline = canSeed && (continuation ? this.baseline : prepareBaseline(nodes, options, scope, version, data.overflow));
      let diff;
      if (changes && !continuation) diff = renderChanges(this.baseline, baseline, { ...options, baseVersion: view.baseVersion }, snapshotId);
      const baseVersion = continuation ? previous.baseVersion : view.baseVersion;
      const reset = !changes ? undefined : continuation ? previous.reset :
        { baseVersion, resetReason: diff.reason ?? "deltaTooLarge" };
      const useDiff = diff?.view && (diff.view.status === "unchanged" ||
        jsonBytes(diff.view) <= completeTreeBytes(nodes, { ...options, version, snapshotId }));
      const rendered = useDiff ? { ...diff, keys: nodes.map(({ id }) => id) } : renderSemanticView(nodes, {
        ...options, version, snapshotId, overflow: data.overflow, contentLimited, offset: continuation ? previous.offset : 0,
        baseline, reset,
      });
      if (baseline) {
        const { baseReady, baseReason } = rendered.view;
        const reason = baseReason === "continuation" ? null : baseReason ?? null;
        baseline = { ...baseline, ready: baseReady, reason, nodes: reason ? null : baseline.nodes };
      }
      this.check(epoch, signal);
      if (rendered.targets.length) {
        extracted = await extractElements(collection, data, rendered.targets.map(({ id }) => id));
        this.check(epoch, signal);
        for (const { id, ref } of rendered.targets) {
          const element = extracted.get(String(id));
          const { name, role, tag } = nodes[data.indices.get(id)];
          handles.set(ref, element);
          extracted.delete(String(id));
          fingerprints.set(ref, { name, role, tag, semantic: { id, scope, epoch, fingerprint: targetFingerprints.get(id) } });
        }
      }
      const title = redact(await this.page.title().catch(() => "")).slice(0, 300);
      this.check(epoch, signal);
      const keys = new Set(continuation ? previous.keys : []);
      for (const key of rendered.keys) keys.add(key);
      return {
        view: rendered.view, handles, fingerprints, epoch, secretCount, overflow: data.overflow, baseline,
        page: { title, url: safeUrl(this.page.url()) },
        visibleNodeCount: data.visibleNodeCount,
        next: { scope, options, version, keys, baseVersion, reset, snapshotId,
          cursor: rendered.view.nextCursor, offset: rendered.nextOffset, signature: digest, overflow: data.overflow },
      };
    } catch (error) {
      await disposeHandles(handles);
      await this.forgetLostAllocator(allocator);
      throw error;
    } finally {
      await Promise.all([release(collection), extracted && disposeHandles(extracted)]);
    }
  }
}
