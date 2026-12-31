import fs from "node:fs/promises";
import { createHash } from "node:crypto";
import { BrowserApiError, assertApi, toApiError } from "./errors.mjs";
import { disposeHandles, observePage } from "./observation.mjs";
import { safeUrl } from "./origin-policy.mjs";
import { LIMITS } from "./protocol.mjs";
import { querySemantic } from "./semantic-query.mjs";

// An agent reads every observation it asks for, so the default reply names what it can act on
// and where, without computed styles, and stops adding nodes at a byte budget. Refs of nodes
// left out stay valid; `detail: "full"` returns them all.
function summarizeSnapshot(snapshot) {
  const nodes = [];
  let bytes = Buffer.byteLength(JSON.stringify({ ...snapshot, nodes: [] }));
  for (const { styles, clipped, ...node } of snapshot.nodes) {
    if (node.text.length > LIMITS.summaryNodeTextChars) {
      node.text = `${node.text.slice(0, LIMITS.summaryNodeTextChars)}…`;
    }
    const size = Buffer.byteLength(JSON.stringify(node)) + 1;
    if (bytes + size > LIMITS.summaryMaxBytes) break;
    bytes += size;
    nodes.push(node);
  }
  return {
    ...snapshot,
    detail: "summary",
    nodes,
    truncated: snapshot.truncated || nodes.length < snapshot.nodes.length,
  };
}

export async function observeBrowserPage(service, session, record, request) {
  const { sessionId, pageId, view, detail, maxAriaChars, maxNodes, includeScreenshot, label } = request;
  assertApi(!view || (detail === undefined && maxAriaChars === undefined), "INVALID_ARGUMENT",
    "view cannot be combined with detail or maxAriaChars");
  service.assertPageAllowed(session, record);
  if (view) await record.diagnostics.flush();
  const revision = record.documentRevision;
  const { signal } = service.turn;
  await service.invalidate(record);
  const snapshotId = `snapshot-${++service.sequence}`;
  const full = detail === "full";
  let semantic, detailed, capture;
  try {
    const collect = async () => {
      if (view) {
        semantic = await record.semantic.read(request, { snapshotId, signal, secretValues: service.filledSecrets });
        signal.throwIfAborted();
      }
      const scope = semantic?.next.scope ?? request;
      detailed = await observePage(record.page, snapshotId, {
        maxNodes: view ? LIMITS.defaultMaxNodes : maxNodes ?? (full ? LIMITS.defaultMaxNodes : LIMITS.defaultSummaryNodes),
        maxAriaChars: maxAriaChars ?? (full ? LIMITS.defaultMaxAriaChars : LIMITS.defaultSummaryAriaChars),
        rootSelector: scope.rootSelector,
        excludeSelector: scope.excludeSelector ?? undefined,
        visibleOnly: scope.visibleOnly ?? false,
        secretValues: [...service.filledSecrets],
        keepHandles: !view,
      });
    };
    await (record.cursor ? record.cursor.withoutCursor(collect) : collect());
    assertObservationCurrent(service, session, record, revision, signal);
    const scope = semantic?.next.scope ?? request;
    const page = semantic?.page ?? {
      url: safeUrl(record.page.url()), title: (await record.page.title().catch(() => "")).slice(0, 300),
    };
    if (includeScreenshot) capture = await service.captureLocked(session, record, { label: label || snapshotId, snapshotId });
    if (semantic) {
      await record.semantic.confirm(semantic, signal);
      await record.diagnostics.flush();
      record.semantic.check(semantic.epoch, signal);
      assertApi(service.filledSecrets.size === semantic.secretCount, "INCONSISTENT_VIEW", "The secret set changed during observation. Read a fresh tree.");
    }
    assertObservationCurrent(service, session, record, revision, signal);
    const snapshot = {
      snapshotId, sessionId, pageId, documentRevision: revision, page,
      environment: structuredClone(session.environment),
      evidenceContext: structuredClone(session.evidenceContext),
      rootSelector: scope.rootSelector ?? "body",
      ...(scope.excludeSelector != null && { excludeSelector: scope.excludeSelector }),
      visibleOnly: scope.visibleOnly ?? false,
      subframeCount: detailed.subframeCount,
      logs: record.diagnostics.logSummary(),
      ...(capture && { captureId: capture.captureId }),
      ...(capture?.path && { capturePath: capture.path }),
    };
    const evidence = {
      ...snapshot,
      ariaSnapshot: detailed.ariaSnapshot,
      ariaSnapshotTruncated: detailed.ariaSnapshotTruncated,
      ariaSnapshotSha256: detailed.ariaSnapshotFull === null ? null :
        createHash("sha256").update(detailed.ariaSnapshotFull).digest("hex"),
      nodes: detailed.nodes,
      truncated: detailed.truncated,
      visibleNodeCount: detailed.visibleNodeCount,
    };
    const targets = semantic ?? detailed;
    record.handles = targets.handles;
    record.fingerprints = targets.fingerprints;
    record.lastSnapshotId = snapshotId;
    record.semanticSnapshot = Boolean(semantic);
    record.diagnostics.markObserved();
    service.snapshots.set(snapshotId, {
      snapshot: evidence, ariaSnapshotFull: detailed.ariaSnapshotFull, sessionId, pageId,
      documentRevision: revision, actionSequence: record.actionSequence,
    });
    if (semantic) {
      record.semantic.latest = semantic.next;
      if (semantic.baseline) {
        record.semantic.baseline = semantic.baseline;
        record.semantic.resetScope = null;
      }
      return { ...snapshot, visibleNodeCount: semantic.visibleNodeCount,
        ...(semantic.overflow && { visibleNodeCountIsLowerBound: true }), view: semantic.view };
    }
    return full ? evidence : summarizeSnapshot(evidence);
  } catch (error) {
    await Promise.all([detailed?.handles && disposeHandles(detailed.handles), semantic?.handles && disposeHandles(semantic.handles)]);
    if (capture) {
      const artifact = service.captures.get(capture.captureId);
      service.captures.delete(capture.captureId);
      if (artifact) await fs.rm(artifact.path, { force: true }).catch(() => {});
    }
    if (view && !(error instanceof BrowserApiError)) {
      throw new BrowserApiError(error?.name === "TimeoutError" ? "TIMEOUT" : "OBSERVATION_FAILED",
        "The browser could not complete the semantic view. Read a fresh tree.");
    }
    throw toApiError(error, "OBSERVATION_FAILED");
  }
}

export async function inspectSemanticNode(service, session, record, query) {
  await record.diagnostics.flush();
  const { lastSnapshotId: snapshotId, documentRevision: revision } = record;
  const { signal } = service.turn;
  assertApi(record.semanticSnapshot && snapshotId, "STALE_VIEW", "Read a current semantic view before resolving its keys.");
  if (query.type !== "self") return inspectSemanticQuery(service, session, record, query, { snapshotId, revision, signal });
  const existing = [...record.fingerprints].find(([, value]) => String(value.semantic?.id) === query.key);
  const bound = await record.semantic.resolveSelf(query, {
    snapshotId, signal, secretValues: service.filledSecrets, handleCount: record.handles.size,
    existing: existing && { ref: existing[0], element: record.handles.get(existing[0]) },
  });
  try {
    await record.diagnostics.flush();
    record.semantic.check(bound.epoch, signal);
    assertObservationCurrent(service, session, record, revision, signal);
    assertApi(record.lastSnapshotId === snapshotId, "STALE_VIEW", "The semantic snapshot expired while resolving its key.");
    if (bound.element) {
      assertApi(service.filledSecrets.size === bound.secretCount, "INCONSISTENT_VIEW", "The secret set changed during inspection.");
      record.handles.set(bound.nodeRef, bound.element);
      record.fingerprints.set(bound.nodeRef, bound.fingerprint);
    }
    return { sessionId: session.sessionId, pageId: record.pageId, snapshotId, key: query.key, version: query.version,
      actionable: bound.actionable, ...(bound.nodeRef && { nodeRef: bound.nodeRef }) };
  } catch (error) {
    await bound.element?.dispose().catch(() => {});
    throw error;
  }
}

// find, relations and extract read the view that key came from. They keep its
// snapshot and add refs for what they return.
async function inspectSemanticQuery(service, session, record, query, { snapshotId, revision, signal }) {
  const bound = await querySemantic(record.semantic, query, {
    snapshotId, signal, secretValues: service.filledSecrets, handles: record.handles, fingerprints: record.fingerprints,
  });
  try {
    await record.diagnostics.flush();
    record.semantic.check(bound.epoch, signal);
    assertObservationCurrent(service, session, record, revision, signal);
    assertApi(record.lastSnapshotId === snapshotId, "STALE_VIEW", "The semantic snapshot expired during the query.");
    assertApi(service.filledSecrets.size === bound.secretCount, "INCONSISTENT_VIEW", "The secret set changed during inspection.");
    for (const { ref, element, fingerprint } of bound.bindings) {
      record.handles.set(ref, element);
      record.fingerprints.set(ref, fingerprint);
    }
    bound.commit();
    return { sessionId: session.sessionId, pageId: record.pageId, ...bound.result };
  } catch (error) {
    await Promise.all(bound.bindings.map(({ element }) => element.dispose().catch(() => {})));
    throw error;
  }
}

function assertObservationCurrent(service, session, record, revision, signal) {
  signal.throwIfAborted();
  service.assertPageAllowed(session, record);
  if (record.documentRevision !== revision || record.page.isClosed()) {
    throw new BrowserApiError("STALE_SNAPSHOT", "The page navigated or closed during observation", {
      documentRevision: record.documentRevision,
    });
  }
}
