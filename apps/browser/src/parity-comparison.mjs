// SPDX-License-Identifier: MPL-2.0
import { compareSnapshots, DEFAULT_STYLE_PROPERTIES } from "./comparator.mjs";
import { assertApi } from "./errors.mjs";
import { classifyParityRecords, summarizeParityFindings } from "./parity-classification.mjs";
import { normalizeParityContract } from "./parity-contract.mjs";
import { analyzeParityGeometry } from "./parity-geometry.mjs";

const MAX_PIXEL_RATIO = 0.05;
const severity = ["mismatch", "unverified", "uncertain", "rule-difference", "extension", "expected"];
const bySeverity = (left, right) => severity.indexOf(left.disposition) - severity.indexOf(right.disposition);

// The comparator's node shape, built from every private semantic record rather
// than the sliced public summary.
function rawSnapshot({ snapshot, projection }, alias) {
  const roots = projection.records.filter(({ layout, parentId }) => layout && parentId === null);
  const scoped = projection.coverage.raster === "contextOnly" && roots.length > 0;
  const x = scoped ? Math.min(...roots.map(({ layout }) => layout.box.x)) : 0;
  const y = scoped ? Math.min(...roots.map(({ layout }) => layout.box.y)) : 0;
  return {
    ariaSnapshotFull: snapshot.ariaSnapshotFull,
    nodes: projection.records.filter(({ semantic, layout }) => semantic && layout).map((record) => ({
      ...record.semantic, ref: `${alias}${record.id}`, stableId: record.canonicalId ?? record.testId ?? record.domId,
      bounds: { ...record.layout.box, x: record.layout.box.x - x, y: record.layout.box.y - y },
    })),
  };
}

// Raw results keep measurements and references only. Page text, names, IDs
// and CSS values never enter a parity report.
function rawReport(result) {
  if (result.status === "blocked") return { status: result.status, environmentMismatch: result.environmentMismatch };
  const local = (ref) => ref === undefined ? null : Number(ref.slice(1));
  return {
    status: result.status,
    summary: result.summary,
    matchedCount: result.matchedCount,
    // Pairs below full role/name uniqueness never support a parity conclusion.
    weakPairs: result.matching.filter(({ confidence }) => confidence < 0.9)
      .map(({ referenceNode, candidateNode, strategy, confidence }) =>
        ({ referenceId: local(referenceNode), candidateId: local(candidateNode), strategy, confidence })),
    findings: result.findings.map(({ kind, severity: level, referenceNode, candidateNode, property, delta }, index) => ({
      id: index + 1, kind, severity: level,
      referenceId: local(referenceNode), candidateId: local(candidateNode),
      ...(property && { property }), ...(delta && { delta }),
    })),
    raster: result.raster,
  };
}

// Positioning is measured as geometry. Only the comparator's visual style
// properties are independent style evidence.
function visualStyles(projection) {
  return { ...projection, records: projection.records.map((record) => record.semantic ? { ...record, semantic: {
    ...record.semantic,
    styles: Object.fromEntries(Object.entries(record.semantic.styles)
      .filter(([property]) => DEFAULT_STYLE_PROPERTIES.includes(property))),
  } } : record) };
}

function changedStyles(reference, candidate, { referenceId, candidateId }) {
  const from = reference.records.find(({ id }) => id === referenceId).semantic.styles;
  const to = candidate.records.find(({ id }) => id === candidateId).semantic.styles;
  return Object.keys({ ...from, ...to }).filter((property) => from[property] !== to[property]);
}

// Combines identity classification with the geometry pass. Every finding has
// one primary group or is listed as a residual, in whole or in part.
export function explainParity(reference, candidate, expectations, facts, rawFindings = []) {
  const visual = { reference: visualStyles(reference), candidate: visualStyles(candidate) };
  const classified = classifyParityRecords(visual.reference, visual.candidate, expectations, facts);
  const geometry = analyzeParityGeometry(reference, candidate, classified);
  const informational = [];
  const findings = classified.findings.filter((finding) => {
    if (finding.aspect !== "layout-only" && finding.aspect !== "identity") return true;
    const side = finding.referenceId === null ? "candidate" : "reference";
    const id = finding[`${side}Id`];
    if (!geometry.informational[side].has(id)) return true;
    informational.push({ referenceId: finding.referenceId, candidateId: finding.candidateId, aspect: "layout-only" });
    return false;
  }).map((finding) => finding.aspect === "style"
    ? { ...finding, fields: changedStyles(visual.reference, visual.candidate, finding) } : finding);

  const groupIds = new Map(geometry.groups.map(({ key }, index) => [key, index + 1]));
  const parentAspects = ["wrong-parent", "unresolved-parent"];
  const structural = findings.filter(({ aspect }) => aspect === "order" || parentAspects.includes(aspect));
  let nextId = classified.findings.length;
  for (const { groupKey, relatedGroupKeys, candidateCauses, ...finding } of geometry.findings) {
    const rawFindingIds = rawFindings.filter(({ kind, referenceId, candidateId }) => kind === "geometry" &&
      referenceId === finding.referenceId && candidateId === finding.candidateId).map(({ id }) => id);
    // Link a displaced box to the order or parent finding of its nearest ancestor.
    let related = [];
    if (finding.reason === "order" || parentAspects.includes(finding.reason)) {
      for (let id = finding.referenceId; id !== null && !related.length;
        id = reference.records.find((record) => record.id === id).parentId) {
        related = structural.filter(({ referenceId }) => referenceId === id);
      }
    }
    findings.push({
      id: ++nextId, ...finding, groupId: groupIds.get(groupKey) ?? null,
      ...(relatedGroupKeys.length && { relatedGroupIds: relatedGroupKeys.map((key) => groupIds.get(key)) }),
      ...(candidateCauses && { candidateCauses: candidateCauses.map((key) => key.split(":"))
        .map(([basis, id]) => ({ basis, referenceId: Number(id) })) }),
      ...(related.length && { relatedFindingIds: related.map(({ id }) => id) }),
      ...(rawFindingIds.length && { rawFindingIds }),
    });
  }

  const groups = geometry.groups.map(({ key, ...group }) => {
    const members = findings.filter(({ groupId }) => groupId === groupIds.get(key));
    // A group can explain only the second axis of findings counted elsewhere.
    const related = findings.filter(({ relatedGroupIds }) => relatedGroupIds?.includes(groupIds.get(key)));
    return { id: groupIds.get(key), ...group, affected: members.length,
      disposition: [...members, ...related].toSorted(bySeverity)[0].disposition,
      members: members.map(({ id }) => id), relatedFindings: related.map(({ id }) => id) };
  }).toSorted(bySeverity);
  const residuals = findings.filter(({ aspect, groupId, residual }) =>
    aspect !== "geometry" || groupId === null || Object.keys(residual).length > 0)
    .toSorted(bySeverity).map(({ id }) => id);
  const { disposition, counts } = summarizeParityFindings(findings);
  return {
    disposition, counts, contractDigest: classified.contractDigest, coverage: classified.coverage,
    groups, residuals, findings, informational, totals: totalsOf(findings, groups, residuals),
  };
}

const totalsOf = (findings, groups, residuals) => ({
  findings: findings.length, grouped: findings.filter(({ groupId }) => groupId != null).length,
  groups: groups.length, residuals: residuals.length,
});

// Evidence is what BrowserService.loadParityEvidence returns for each side.
export async function compareParityEvidence({ reference, candidate, contract, diffPath }) {
  assertApi(reference.snapshot.excludeSelector === candidate.snapshot.excludeSelector &&
    reference.explicitRoot === candidate.explicitRoot &&
    reference.projection.coverage.raster === candidate.projection.coverage.raster,
  "EVIDENCE_MISMATCH", "Parity reads need the same scope mode and exclusion policy");
  // The raw comparison runs uncapped so that no evidence is lost to slicing.
  const result = await compareSnapshots({
    referenceSnapshot: rawSnapshot(reference, "r"),
    candidateSnapshot: rawSnapshot(candidate, "c"),
    referenceCapture: reference.capture,
    candidateCapture: candidate.capture,
    diffPath,
    policy: { maxFindings: Number.MAX_SAFE_INTEGER, includeMatching: true, maxPixelMismatchRatio: MAX_PIXEL_RATIO },
  });
  const raw = rawReport(result);
  if (raw.status === "blocked") {
    // Different environments are not comparable, so nothing is attributed.
    return {
      disposition: "unverified", counts: summarizeParityFindings([]).counts,
      contractDigest: normalizeParityContract(contract).digest,
      coverage: { reference: reference.projection.coverage, candidate: candidate.projection.coverage },
      groups: [], residuals: [], findings: [], informational: [], totals: totalsOf([], [], []), raw,
    };
  }
  raw.raster.mode = reference.projection.coverage.raster;
  return {
    ...explainParity(reference.projection, candidate.projection, contract, {
      ariaChanged: reference.snapshot.ariaSnapshotFull !== candidate.snapshot.ariaSnapshotFull,
      rasterAboveThreshold: raw.raster.mismatchRatio > MAX_PIXEL_RATIO,
    }, raw.findings),
    raw,
  };
}
