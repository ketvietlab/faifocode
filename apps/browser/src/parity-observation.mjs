// SPDX-License-Identifier: MPL-2.0
import { BrowserApiError } from "./errors.mjs";
import { assertValidSelector, bindDescriptors, descriptorScript, disposeHandles, INTERESTING_SELECTOR,
  observedElements, redactSecrets, SECRET_INPUTS, viewportVisibility } from "./observation.mjs";
import { parityCollector } from "./parity-collection.mjs";
import { settleParityPage } from "./parity-stability.mjs";

const COLLECT_PARITY = parityCollector(descriptorScript, viewportVisibility);

export async function observeParityPage(page, snapshotId, {
  maxNodes, maxAriaChars, rootSelector, excludeSelector, secretValues, limits, remaining, signal,
}) {
  if (rootSelector !== undefined) await assertValidSelector(page, rootSelector, "rootSelector");
  if (excludeSelector !== undefined) await assertValidSelector(page, excludeSelector, "excludeSelector");
  const root = rootSelector ?? "body";
  // Reserve time for the screenshot and confirmation if frames are throttled.
  const settled = await page.evaluate(settleParityPage, Math.ceil(remaining() / 2));
  signal.throwIfAborted();
  const collection = await page.evaluateHandle(COLLECT_PARITY, {
    root, exclude: excludeSelector ?? null, selector: INTERESTING_SELECTOR, limit: maxNodes,
    snapshotId, limits, secretValues, secretSelector: SECRET_INPUTS, remainingMs: remaining(),
  });
  let handles;
  const stop = async () => {
    await collection.evaluate(({ stop }) => stop?.()).catch(() => {});
    await collection.dispose().catch(() => {});
  };
  try {
    const data = await collection.evaluate(({ data }) => data);
    if (data.redactionLimited) {
      throw new BrowserApiError("PARITY_REDACTION_LIMIT", "The scoped capture exceeded its redaction input limit");
    }
    if (data.rootCount === 0) {
      throw new BrowserApiError("OBSERVATION_ROOT_NOT_FOUND", "Observation root was not found", { rootSelector });
    }
    if (data.rootExcluded) throw new BrowserApiError("PARITY_ROOT_EXCLUDED", "The parity root is excluded");
    if (data.rootCount !== 1) throw new BrowserApiError("PARITY_ROOT_AMBIGUOUS", "Parity requires exactly one observation root");
    signal.throwIfAborted();
    const { descriptors, rootBounds, visibleNodeCount, visited, records, reasons, scopedSecrets, ariaLimited } = data;
    const bound = bindDescriptors(descriptors, rootBounds, snapshotId, true, await observedElements(collection));
    handles = bound.handles;
    signal.throwIfAborted();
    if (!settled) reasons.push("deadline");
    if (ariaLimited) reasons.push("byteLimit");

    let ariaSnapshotFull = null;
    if (excludeSelector === undefined && !ariaLimited &&
        !reasons.some((reason) => ["traversalLimit", "depthLimit", "recordLimit", "unsupported"].includes(reason))) {
      // Playwright's default-mode ARIA read is scoped to this light-DOM root.
      // An excluded subtree cannot be removed from this API's result.
      const raw = await page.locator(`css:light=${root}`).ariaSnapshot({ timeout: remaining() }).catch(() => null);
      if (raw !== null) {
        if (Buffer.byteLength(raw) <= limits.bytes) {
          ariaSnapshotFull = redactSecrets(raw, [...scopedSecrets, ...secretValues].sort((a, b) => b.length - a.length));
        } else {
          reasons.push("byteLimit");
        }
      }
    }
    signal.throwIfAborted();
    const projection = {
      version: 1, records, coverage: {
        visited, retained: records.length, complete: false, stable: true,
        reasons: [...new Set(reasons)],
        aria: excludeSelector === undefined ? "missing" : "excluded",
        raster: rootSelector !== undefined || excludeSelector !== undefined ? "contextOnly" : "viewport",
        summaryTruncated: false,
      },
    };
    return {
      ...bound, projection, ariaSnapshotFull,
      ariaSnapshot: ariaSnapshotFull === null ? null : ariaSnapshotFull.slice(0, maxAriaChars),
      ariaSnapshotTruncated: (ariaSnapshotFull?.length ?? 0) > maxAriaChars,
      truncated: visibleNodeCount > bound.nodes.length, visibleNodeCount,
      subframeCount: Math.max(0, page.frames().length - 1),
      finish: () => collection.evaluate(({ finish }) => finish()), stop,
    };
  } catch (error) {
    await Promise.all([handles && disposeHandles(handles), stop()]);
    throw error;
  }
}
