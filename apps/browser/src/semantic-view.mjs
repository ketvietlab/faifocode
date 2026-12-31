import { createHash, randomUUID } from "node:crypto";
import { assertApi, BrowserApiError } from "./errors.mjs";
import { assertValidSelector, collectSecretValues, disposeHandles, redactSecrets } from "./observation.mjs";
import { LIMITS } from "./protocol.mjs";
import { safeUrl, redactText } from "./redaction.mjs";
import { acquireSemanticAllocator, ALLOCATOR_FACTORY, collectSemantic, installSemanticAllocator } from "./semantic-collection.mjs";
import { renderSemanticView } from "./semantic-render.mjs";

const stale = () => new BrowserApiError("STALE_VIEW", "The semantic view no longer matches this document and scope. Read a fresh tree.");
const release = (handle) => handle?.dispose().catch(() => {});
const signature = (value) => createHash("sha256").update(JSON.stringify(value)).digest("hex");
const same = (left, right) => JSON.stringify(left) === JSON.stringify(right);
const cells = new Set(["cell", "gridcell", "rowheader", "columnheader"]);
const states = new Set([
  "enabled", "disabled", "checked", "mixed", "expanded", "collapsed", "selected", "pressed", "current",
  "required", "readonly", "invalid", "focused",
]);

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

function targetSignature(collection, id) {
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

// Per page, one weak allocator and one continuation chain. Only a digest and
// keys already sent to the client survive a read; ElementHandles stay in the
// ordinary snapshot store owned by BrowserService.
export class SemanticView {
  constructor(page, factory) {
    this.page = page;
    this.factory = factory;
    this.epoch = 0;
    this.allocator = null;
    this.latest = null;
  }

  clear() {
    const allocator = this.allocator;
    this.allocator = null;
    this.latest = null;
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
    if (!alive && this.allocator === allocator) await this.clear();
  }

  async collect(allocator, scope, targets = []) {
    try {
      const result = await this.page.evaluate(collectSemantic, {
        allocate: allocator, scope, limit: LIMITS.maxViewScopeNodes, targets, metadataOnly: true,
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

  async read(request, { snapshotId, signal, secretValues }) {
    const { view } = request;
    const epoch = this.epoch;
    const previous = this.latest;
    const continuation = view.cursor !== undefined;
    const subtree = view.mode === "subtree";
    const inherited = continuation ? previous : subtree && previous ? { scope: previous.scope } : null;
    const { scope, options } = configuration(request, inherited);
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

    let collection, selected;
    const handles = new Map();
    const fingerprints = new Map();
    const extracted = new Map();
    try {
      const scopeOptions = { allocate: allocator, scope, limit: LIMITS.maxViewScopeNodes };
      collection = await this.page.evaluateHandle(collectSemantic, scopeOptions);
      const data = indexCollection(await collection.evaluate(({ metadata, overflow, visibleNodeCount, foundRoot }) => ({
        metadata, overflow, visibleNodeCount, foundRoot,
      })));
      this.check(epoch, signal);
      const digest = signature(data.metadata);
      if (continuation && (digest !== previous.signature || data.overflow || !data.foundRoot)) {
        this.latest = null;
        throw stale();
      }
      assertApi(data.foundRoot, subtree ? "STALE_VIEW" : "OBSERVATION_ROOT_NOT_FOUND", "Observation root was not found");
      const fieldSecrets = await collectSecretValues(this.page);
      const secretCount = secretValues.size;
      const secrets = [...new Set([...fieldSecrets, ...secretValues])].sort((a, b) => b.length - a.length);
      const redact = (value) => redactText(redactSecrets(value, secrets), Number.MAX_SAFE_INTEGER);
      const targetFingerprints = new Map();
      const nodes = data.metadata.map((node) => {
        const fingerprint = targetSignature(data, node.id);
        if (fingerprint !== null) targetFingerprints.set(node.id, fingerprint);
        return { ...node, name: redact(node.name), label: redact(node.label), actionable: fingerprint !== null };
      });
      const version = continuation ? previous.version : `v-${randomUUID()}`;
      const contentLimited = data.metadata.some((node) => node.abbreviated);
      const rendered = renderSemanticView(nodes, {
        ...options, version, snapshotId, overflow: data.overflow, contentLimited, offset: continuation ? previous.offset : 0,
      });
      this.check(epoch, signal);
      if (rendered.targets.length) {
        selected = await collection.evaluateHandle(({ captured }, targets) => {
          const elements = { __proto__: null };
          for (const { id, index } of targets) elements[id] = captured[index].element;
          return elements;
        }, rendered.targets.map(({ id }) => ({ id, index: data.indices.get(id) })));
        for (const [id, handle] of await selected.getProperties()) extracted.set(id, handle);
        this.check(epoch, signal);
        for (const { id, ref } of rendered.targets) {
          const element = extracted.get(String(id))?.asElement();
          assertApi(element, "INCONSISTENT_VIEW", "A collected target did not resolve to its original element");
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
        view: rendered.view, handles, fingerprints, epoch, secretCount, overflow: data.overflow,
        page: { title, url: safeUrl(this.page.url()) },
        visibleNodeCount: data.visibleNodeCount,
        next: { scope, options, version, keys, baseVersion: subtree ? view.baseVersion ?? previous?.baseVersion : undefined,
          cursor: rendered.view.nextCursor, offset: rendered.nextOffset, signature: digest },
      };
    } catch (error) {
      await disposeHandles(handles);
      await this.forgetLostAllocator(allocator);
      throw error;
    } finally {
      await Promise.all([release(collection), release(selected), disposeHandles(extracted)]);
    }
  }
}
