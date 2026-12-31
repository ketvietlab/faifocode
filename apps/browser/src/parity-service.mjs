// SPDX-License-Identifier: MPL-2.0
import { createHash, createHmac, randomBytes, randomUUID, timingSafeEqual } from "node:crypto";
import { assertApi } from "./errors.mjs";
import { withoutSecrets } from "./login-store.mjs";
import { PARITY_LIMITS } from "./parity-collection.mjs";
import { compareParityEvidence } from "./parity-comparison.mjs";
import { normalizeParityContract } from "./parity-contract.mjs";
import { parityPage, parityReport } from "./parity-report.mjs";
import { LIMITS } from "./protocol.mjs";

function liveState(service, { sessionId, pageId }) {
  const record = service.sessions.get(sessionId)?.pages.get(pageId);
  if (record && !record.page.isClosed()) return [record.documentRevision, record.actionSequence];
  return null;
}

const requestDigest = ({ reference, candidate, label }, digest) => createHash("sha256").update(JSON.stringify([
  reference.snapshotId, reference.captureId, candidate.snapshotId, candidate.captureId, label, digest,
])).digest("hex");
const staleCursor = (condition) => assertApi(condition, "PARITY_CURSOR_STALE",
  "The parity cursor no longer identifies a report for these inputs and page states");

export class ParityReports {
  #key = randomBytes(32);

  #cursor(id, index) {
    const token = `${id}.${index.toString(16).padStart(8, "0")}`;
    const signature = createHmac("sha256", this.#key).update(token).digest("base64url");
    return `${token}.${signature}`;
  }

  #continue(service, cursor, binding, maxBytes) {
    const parts = /^([0-9a-f-]{36})\.([0-9a-f]{8})\.[A-Za-z0-9_-]{43}$/.exec(cursor);
    staleCursor(parts && parts[0] === cursor);
    const [, id, offset] = parts;
    const start = Number.parseInt(offset, 16);
    const cursorAt = (index) => this.#cursor(id, index);
    staleCursor(timingSafeEqual(Buffer.from(cursorAt(start)), Buffer.from(cursor)));
    const entry = service.parityEvidence.get(id);
    staleCursor(entry && entry.binding === binding && start > 0 && start < entry.report.records.length);
    if (!entry.pages.every((page) => JSON.stringify(liveState(service, page)) === JSON.stringify(page.state))) {
      service.parityEvidence.delete(id);
      staleCursor(false);
    }
    return parityPage(entry.report, start, maxBytes, cursorAt);
  }

  async compare(service, input) {
    const { reference, candidate, parity, maxBytes = LIMITS.defaultViewBytes } = input;
    const { cursor, ...expected } = parity;
    const { contract, digest } = normalizeParityContract(expected);
    const binding = requestDigest(input, digest);
    if (cursor !== undefined) return this.#continue(service, cursor, binding, maxBytes);

    const signal = service.turn.signal;
    const from = service.loadParityEvidence("Reference", reference);
    const to = service.loadParityEvidence("Candidate", candidate);
    const evidence = [from, to];
    const pages = evidence.map(({ capture: { sessionId, pageId } }) => ({ sessionId, pageId,
      state: liveState(service, { sessionId, pageId }) }));
    const current = () => evidence.every(({ snapshot, projection }, index) => {
      const state = liveState(service, pages[index]);
      return state && JSON.stringify(state) === JSON.stringify(pages[index].state) &&
        service.parityEvidence.get(snapshot.snapshotId)?.projection === projection;
    });
    const assertCurrent = () => assertApi(current(), "PARITY_EVIDENCE_UNAVAILABLE",
      "A parity page changed, closed or lost evidence during comparison");
    assertCurrent();
    const result = await compareParityEvidence({ reference: from, candidate: to, contract });
    signal.throwIfAborted();
    assertCurrent();

    const environments = withoutSecrets({ reference: from.capture.environment, candidate: to.capture.environment },
      service.filledSecrets);
    const report = parityReport(result, {
      evidence: { reference, candidate }, environments,
      limits: { ...PARITY_LIMITS, retainedBytes: service.parityEvidence.maxBytes },
      rasterMode: from.projection.coverage.raster,
    });
    const id = randomUUID();
    const first = parityPage(report, 0, maxBytes, (index) => this.#cursor(id, index));
    if (first.nextCursor) {
      const evidenceIds = [reference.snapshotId, candidate.snapshotId];
      const sessionIds = [...new Set(pages.map(({ sessionId }) => sessionId))];
      assertApi(service.parityEvidence.set(id, { report, binding, pages, evidenceIds, sessionIds }),
        "PARITY_EVIDENCE_UNAVAILABLE", "The parity report and its captures no longer fit in the evidence cache");
    }
    return first;
  }
}
