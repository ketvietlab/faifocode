// SPDX-License-Identifier: MPL-2.0

const MAX_RETAINED_BYTES = 16 * 1024 * 1024;
const unstable = new Set(["fontPending", "mutation", "geometryChanged", "deadline"]);

function parityBytes(value) {
  return Buffer.byteLength(JSON.stringify(value));
}

export function finalizeParity(projection, {
  reasons = [], summaryTruncated, ariaSnapshotFull, byteLimit,
}) {
  const { coverage } = projection;
  const flags = new Set([...coverage.reasons, ...reasons]);
  coverage.summaryTruncated = summaryTruncated;
  if (coverage.aria !== "excluded") {
    if (ariaSnapshotFull === null) flags.add("missingRequired");
    else if (parityBytes(projection) + parityBytes(ariaSnapshotFull) > byteLimit) {
      flags.add("byteLimit");
      ariaSnapshotFull = null;
    }
    coverage.aria = ariaSnapshotFull === null ? "missing" : "full";
  }
  coverage.reasons = [...flags];
  coverage.stable = !coverage.reasons.some((reason) => unstable.has(reason));
  coverage.complete = coverage.stable && flags.size === 0;
  if (ariaSnapshotFull !== null && parityBytes(projection) + parityBytes(ariaSnapshotFull) > byteLimit) {
    coverage.reasons = [...flags.add("byteLimit")];
    coverage.aria = "missing";
    coverage.complete = false;
    ariaSnapshotFull = null;
  }
  return { projection, ariaSnapshotFull };
}

// Private evidence and later comparison reports share this FIFO byte budget.
// Values carry their owning sessions/pages so closing either side can expire them.
export class ParityEvidenceStore {
  #entries = new Map();
  #bytes = 0;

  constructor(maxBytes = MAX_RETAINED_BYTES) {
    this.maxBytes = maxBytes;
  }

  get bytes() { return this.#bytes; }

  get(key) {
    return this.#entries.get(key)?.value;
  }

  set(key, value) {
    const bytes = parityBytes(value);
    this.delete(key);
    if (bytes > this.maxBytes) return false;
    while (this.#bytes + bytes > this.maxBytes) this.delete(this.#entries.keys().next().value);
    if (value.evidenceIds?.some((id) => !this.#entries.has(id))) return false;
    this.#entries.set(key, { value, bytes });
    this.#bytes += bytes;
    return true;
  }

  delete(key) {
    const entry = this.#entries.get(key);
    if (!entry) return;
    this.#bytes -= entry.bytes;
    this.#entries.delete(key);
    if (entry.value.projection) this.deleteWhere((value) => value.evidenceIds?.includes(key));
  }

  deleteWhere(predicate) {
    for (const [key, { value }] of this.#entries) {
      if (predicate(value)) this.delete(key);
    }
  }

  clear() {
    this.#entries.clear();
    this.#bytes = 0;
  }
}
