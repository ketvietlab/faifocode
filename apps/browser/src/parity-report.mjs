// SPDX-License-Identifier: MPL-2.0
import { assertApi } from "./errors.mjs";
import { jsonBytes } from "./reply-size.mjs";

// Each record can advance a page independently. List fields with unbounded
// membership are streamed under their owner ID rather than sliced.
export function parityReport(result, { evidence, environments, limits, rasterMode }) {
  const { raw, groups, findings, residuals, informational } = result;
  const header = {
    mode: "design-parity", version: 1, disposition: result.disposition, evidence,
    contractDigest: result.contractDigest, counts: result.counts, totals: result.totals,
    rawStatus: raw.status, rasterMode,
    complete: [result.coverage.reference.complete, result.coverage.candidate.complete],
  };
  const groupDetails = [];
  const records = groups.map(({ members, relatedFindings, measurements, ...group }) => {
    for (const measurement of measurements) groupDetails.push({ kind: "measurement", groupId: group.id, ...measurement });
    for (const findingId of members) groupDetails.push({ kind: "member", groupId: group.id, findingId });
    for (const findingId of relatedFindings) groupDetails.push({ kind: "related-member", groupId: group.id, findingId });
    return { kind: "group", ...group };
  });
  for (const side of ["reference", "candidate"]) {
    records.push({ kind: "coverage", side, ...result.coverage[side] });
    records.push({ kind: "environment", side, ...environments[side] });
  }
  records.push({ kind: "limits", ...limits });
  if (raw.summary) records.push({ kind: "raw-summary", ...raw.summary, matchedCount: raw.matchedCount,
    findings: raw.findings.length, weakPairs: raw.weakPairs.length });
  if (raw.raster) {
    const { width, height, scale, differentPixels, comparedPixels, ignoredPixels, mismatchRatio } = raw.raster;
    records.push({ kind: "raster", width, height, scale, differentPixels, comparedPixels, ignoredPixels, mismatchRatio });
  }
  if (raw.environmentMismatch) records.push({ kind: "environment-mismatch", fields: raw.environmentMismatch });
  for (const detail of groupDetails) records.push(detail);
  const findingById = new Map(findings.map((finding) => [finding.id, finding]));
  const isResidual = new Set(residuals);
  const appendFinding = (id, kind) => {
    const { rawFindingIds, relatedGroupIds, relatedFindingIds, candidateCauses, ...finding } = findingById.get(id);
    records.push({ kind, ...finding });
    for (const [field, values] of Object.entries({ rawFindingIds, relatedGroupIds, relatedFindingIds, candidateCauses })) {
      for (const value of values ?? []) records.push({ kind: "finding-link", findingId: id, field, value });
    }
  };
  for (const { id } of findings) if (!isResidual.has(id)) appendFinding(id, "finding");
  for (const { kind: aspect, ...finding } of raw.findings ?? []) records.push({ kind: "raw-finding", aspect, ...finding });
  for (const weakPair of raw.weakPairs ?? []) records.push({ kind: "weak-pair", ...weakPair });
  for (const item of informational) records.push({ kind: "informational", ...item });
  for (const id of residuals) appendFinding(id, "residual");
  return { header, records };
}

export function parityPage({ header, records }, start, maxBytes, cursorAt) {
  const page = { ...header, records: [], nextCursor: null };
  const headerBytes = jsonBytes(page);
  // Each cursor for this report has the same encoded length.
  const cursorBytes = jsonBytes(cursorAt(start + 1)) - jsonBytes(null);
  let bytes = headerBytes;
  let end = start;
  for (let index = start; index < records.length; index++) {
    bytes += jsonBytes(records[index]) + Number(index > start);
    if (bytes > maxBytes) break;
    // The last record can fit without reserving room for a continuation cursor.
    if (index + 1 === records.length || bytes + cursorBytes <= maxBytes) end = index + 1;
  }
  assertApi(headerBytes <= maxBytes && (end > start || end === records.length),
    "PARITY_BUDGET_TOO_SMALL", "The next parity report record cannot fit in maxBytes");
  page.records = records.slice(start, end);
  if (end < records.length) page.nextCursor = cursorAt(end);
  return page;
}
