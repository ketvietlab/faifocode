import fs from "node:fs/promises";
import { createHash } from "node:crypto";
import { BrowserApiError, assertApi, toApiError } from "./errors.mjs";
import { disposeHandles, observePage } from "./observation.mjs";
import { PARITY_LIMITS } from "./parity-collection.mjs";
import { finalizeParity } from "./parity-evidence.mjs";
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

function parityWindow(turnSignal, duration) {
  const end = performance.now() + duration;
  const signal = AbortSignal.any([turnSignal, AbortSignal.timeout(duration)]);
  const remaining = () => Math.max(1, Math.ceil(end - performance.now()));
  const expired = () => performance.now() >= end;
  return {
    signal, remaining, expired,
    async run(operation, release) {
      signal.throwIfAborted();
      let abort;
      const pending = operation();
      try {
        return await Promise.race([pending, new Promise((_, reject) => {
          abort = () => reject(signal.reason);
          signal.addEventListener("abort", abort, { once: true });
        })]);
      } catch (error) {
        if (signal.aborted && release) pending.then(release, () => {}).catch(() => {});
        throw error;
      } finally {
        signal.removeEventListener("abort", abort);
      }
    },
  };
}

async function removeFailedCapture(service, capture) {
  const path = capture.path ?? service.captures.get(capture.captureId)?.path;
  service.captures.delete(capture.captureId);
  if (path) await fs.rm(path, { force: true }).catch(() => {});
}

export async function observeBrowserPage(service, session, record, request, parityLimitOverrides) {
  const { sessionId, pageId, view, detail, maxAriaChars, maxNodes, includeScreenshot, label, parity } = request;
  assertApi(!includeScreenshot || !session.redactBasic, "BASIC_AUTH_CAPTURE_UNAVAILABLE", "HTTP Basic Auth sessions cannot produce screenshots");
  assertApi(!view || (detail === undefined && maxAriaChars === undefined), "INVALID_ARGUMENT",
    "view cannot be combined with detail or maxAriaChars");
  if (parity) {
    assertApi(includeScreenshot === true && !view && (detail === undefined || detail === "summary") &&
      maxAriaChars === undefined && maxNodes === undefined && !request.visibleOnly,
    "INVALID_ARGUMENT", "Parity requires a screenshot and a summary observation");
  }
  service.assertPageAllowed(session, record);
  if (view) await record.diagnostics.flush();
  const revision = record.documentRevision;
  const { signal } = service.turn;
  await service.invalidate(record);
  const snapshotId = `snapshot-${++service.sequence}`;
  const full = detail === "full";
  const parityLimits = parity && { ...PARITY_LIMITS, ...parityLimitOverrides };
  const clock = parity && parityWindow(signal, parityLimits.deadlineMs);
  let semantic, detailed, capture;
  try {
    const collect = async () => {
      if (view) {
        semantic = await record.semantic.read(request, { snapshotId, signal, secretValues: service.filledSecrets });
        signal.throwIfAborted();
      }
      const scope = semantic?.next.scope ?? request;
      const options = {
        maxNodes: view ? LIMITS.defaultMaxNodes : maxNodes ?? (full ? LIMITS.defaultMaxNodes : LIMITS.defaultSummaryNodes),
        maxAriaChars: maxAriaChars ?? (full ? LIMITS.defaultMaxAriaChars : LIMITS.defaultSummaryAriaChars),
        rootSelector: scope.rootSelector,
        excludeSelector: scope.excludeSelector ?? undefined,
        visibleOnly: scope.visibleOnly ?? false,
        secretValues: [...service.filledSecrets],
        redactBasic: session.redactBasic,
        keepHandles: !view,
      };
      if (parity) {
        detailed = await clock.run(() => observePage(record.page, snapshotId, {
          ...options, parity: { limits: parityLimits, remaining: clock.remaining, signal: clock.signal },
        }), (late) => Promise.all([late.stop(), disposeHandles(late.handles)]));
      } else {
        detailed = await observePage(record.page, snapshotId, options);
      }
    };
    let parityReasons;
    const collectAndCapture = async () => {
      await (!parity && record.cursor ? record.cursor.withoutCursor(collect) : collect());
      assertObservationCurrent(service, session, record, revision, signal);
      const readTitle = () => record.page.title().then((title) => session.redactBasic?.(title) ?? title).catch(() => "");
      const page = semantic?.page ?? {
        url: safeUrl(record.page.url()), title: (await (parity ? clock.run(readTitle) : readTitle())).slice(0, 300),
      };
      if (!includeScreenshot) return page;
      const options = { label: label || snapshotId, snapshotId };
      if (!parity) {
        capture = await service.captureLocked(session, record, options);
        return page;
      }
      capture = await clock.run(() => service.captureLocked(session, record, {
        ...options, parityCapture: { signal: clock.signal, timeout: clock.remaining() },
      }), (late) => removeFailedCapture(service, late));
      try {
        parityReasons = await clock.run(detailed.finish);
        if (clock.expired()) parityReasons.push("deadline");
      } catch (error) {
        signal.throwIfAborted();
        parityReasons = clock.signal.aborted || clock.expired() ? ["deadline"] : ["mutation"];
      }
      return page;
    };
    const page = await (parity && record.cursor ? record.cursor.withoutCursor(collectAndCapture) : collectAndCapture());
    if (parity) {
      assertApi(service.sessions.get(sessionId) === session, "SESSION_NOT_FOUND", "The parity session closed during capture");
    }
    const scope = semantic?.next.scope ?? request;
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
      ...(capture?.path && service.exposeArtifactPaths && { capturePath: capture.path }),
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
    let summary;
    if (parity) {
      summary = summarizeSnapshot(evidence);
      const entry = finalizeParity(detailed.projection, {
        reasons: parityReasons, summaryTruncated: summary.truncated || summary.ariaSnapshotTruncated,
        ariaSnapshotFull: detailed.ariaSnapshotFull, byteLimit: parityLimits.bytes,
      });
      if (entry.ariaSnapshotFull === null) {
        // Public ARIA remains a presentation prefix. It cannot substitute for
        // unavailable private ARIA when the comparison checks coverage.
        evidence.ariaSnapshotSha256 = null;
        summary.ariaSnapshotSha256 = null;
      }
      const { coverage } = entry.projection;
      summary.parity = { version: 1, ...coverage, reasons: [...coverage.reasons] };
      service.parityEvidence.set(snapshotId, {
        ...entry, sessionId, pageId, captureId: capture.captureId, explicitRoot: scope.rootSelector !== undefined,
      });
    }
    const targets = semantic ?? detailed;
    record.handles = targets.handles;
    record.fingerprints = targets.fingerprints;
    record.lastSnapshotId = snapshotId;
    record.semanticSnapshot = Boolean(semantic);
    record.diagnostics.markObserved();
    service.snapshots.set(snapshotId, {
      snapshot: evidence, ariaSnapshotFull: parity ? null : detailed.ariaSnapshotFull, sessionId, pageId,
      ...(parity && { parity: true }),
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
    return summary ?? (full ? evidence : summarizeSnapshot(evidence));
  } catch (error) {
    await Promise.all([detailed?.handles && disposeHandles(detailed.handles), semantic?.handles && disposeHandles(semantic.handles)]);
    if (capture) await removeFailedCapture(service, capture);
    if (parity && !signal.aborted && (clock.signal.aborted || clock.expired())) {
      throw new BrowserApiError("PARITY_DEADLINE", "The parity capture exceeded its collection deadline");
    }
    if (view && !(error instanceof BrowserApiError)) {
      throw new BrowserApiError(error?.name === "TimeoutError" ? "TIMEOUT" : "OBSERVATION_FAILED",
        "The browser could not complete the semantic view. Read a fresh tree.");
    }
    throw toApiError(error, "OBSERVATION_FAILED", session.redactBasic);
  } finally {
    if (detailed?.stop) {
      const release = detailed.stop();
      if (!clock.signal.aborted) await clock.run(() => release).catch(() => {});
    }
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
    sessionId: session.sessionId, pageId: record.pageId, snapshotId, signal, secretValues: service.filledSecrets,
    handles: record.handles, fingerprints: record.fingerprints,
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
    return bound.result;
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
