// SPDX-License-Identifier: MPL-2.0
import { normalizeParityContract } from "./parity-contract.mjs";
import { matchParityRecords } from "./parity-matching.mjs";

const priority = ["mismatch", "unverified", "uncertain", "extension"];
const dispositions = [...priority, "rule-difference", "expected"];
const incompleteCoverage = ({ complete, stable, reasons, aria }) =>
  !complete || !stable || reasons.length > 0 || aria === "missing";

export function summarizeParityFindings(findings) {
  const counts = Object.fromEntries(dispositions.map((name) => [name, 0]));
  for (const { disposition } of findings) counts[disposition] += 1;
  const disposition = priority.find((name) => counts[name] > 0 || (name === "uncertain" && counts["rule-difference"] > 0));
  return { disposition: disposition ?? "match", counts };
}

function index(records) {
  return {
    byId: new Map(records.map((record) => [record.id, record])),
    byKey: Map.groupBy(records.filter(({ canonicalId }) => canonicalId !== null), ({ canonicalId }) => canonicalId),
  };
}

function clippingChanges(from, to) {
  return ["layout", "semantic"].filter((field) => Boolean(from?.[field]?.clipped) !== Boolean(to?.[field]?.clipped));
}

function pairFindings(from, to, textRule, incomplete, emit) {
  if (from.semantic && to.semantic) {
    const left = from.semantic;
    const right = to.semantic;
    if (left.role !== right.role) emit("role", "mismatch");
    const textChanged = left.text !== right.text;
    const nameChanged = left.name !== right.name;
    // This duplicate is proven within the paired record on both sides.
    const duplicateName = textChanged && nameChanged && left.text === left.name && right.text === right.name;
    if (textChanged) {
      const disposition = textRule?.expect === "exact" ? "mismatch"
        : textRule?.expect === "variable" ? "expected"
        : "uncertain";
      const fields = duplicateName ? ["text", "name"] : ["text"];
      emit("text", disposition, { fields });
    }
    if (nameChanged && !duplicateName) emit("name", "uncertain");
    const styles = new Set([...Object.keys(left.styles), ...Object.keys(right.styles)]);
    if ([...styles].some((property) => left.styles[property] !== right.styles[property])) emit("style", "mismatch");
  } else if (Boolean(from.semantic) !== Boolean(to.semantic)) {
    emit("role", incomplete ? "unverified" : "mismatch");
  }
  const fields = clippingChanges(from, to);
  if (fields.length) emit("clipping", "mismatch", { fields });
}

function presenceDisposition(expect, side) {
  if (expect === "review-rule") return "rule-difference";
  if (expect === "required" || side === "reference") return "mismatch";
  return expect === "optional-extra" ? "extension" : "uncertain";
}

// Inputs use the same Projection v1 as the collector. The adapter supplies
// aggregate facts only after comparing the exact captures, and can append
// its geometry findings before calling summarizeParityFindings again.
export function classifyParityRecords(reference, candidate, expectations, {
  ariaChanged = false, rasterAboveThreshold = false,
} = {}) {
  const { contract, digest } = normalizeParityContract(expectations);
  const matching = matchParityRecords(reference, candidate);
  const indexed = { reference: index(reference.records), candidate: index(candidate.records) };
  const incomplete = incompleteCoverage(reference.coverage) || incompleteCoverage(candidate.coverage) ||
    reference.coverage.aria !== candidate.coverage.aria ||
    reference.coverage.raster !== candidate.coverage.raster;
  const findings = [];
  const emit = (referenceId, candidateId, aspect, disposition, details) => {
    findings.push({ id: findings.length + 1, referenceId, candidateId, aspect, disposition, ...details });
  };
  const rules = new Map(contract.rules.map((rule) => [`${rule.key}/${rule.aspect}`, rule]));
  const unique = (side, key) => indexed[side].byKey.get(key)?.length === 1;

  for (const { referenceId, candidateId, aspect } of matching.observations) {
    emit(referenceId, candidateId, aspect, aspect === "unresolved-parent" ? "uncertain" : "mismatch");
  }
  for (const { referenceId, candidateId } of matching.pairs) {
    const from = indexed.reference.byId.get(referenceId);
    const to = indexed.candidate.byId.get(candidateId);
    const key = from.canonicalId;
    const textRule = key === to.canonicalId && unique("reference", key) && unique("candidate", key)
      ? rules.get(`${key}/text`) : undefined;
    pairFindings(from, to, textRule, incomplete, (aspect, disposition, details) =>
      emit(referenceId, candidateId, aspect, disposition, details));
  }
  for (const [side, other] of [["reference", "candidate"], ["candidate", "reference"]]) {
    for (const { id, reason } of matching.unmatched[side]) {
      const record = indexed[side].byId.get(id);
      const from = side === "reference" ? record : null;
      const to = side === "candidate" ? record : null;
      if (reason === "presence") {
        const key = record.canonicalId;
        const presenceRule = unique(side, key) && !indexed[other].byKey.has(key)
          ? rules.get(`${key}/presence`) : undefined;
        const disposition = incomplete ? "unverified" : presenceDisposition(presenceRule?.expect, side);
        emit(from?.id ?? null, to?.id ?? null, "presence", disposition);
      } else if (reason === "layout-only") {
        emit(from?.id ?? null, to?.id ?? null, "layout-only", "uncertain");
      } else {
        emit(from?.id ?? null, to?.id ?? null, "identity", "uncertain", { reason });
      }
      const fields = clippingChanges(null, to);
      if (fields.length) emit(null, to.id, "clipping", "mismatch", { fields });
    }
  }
  for (const [ruleIndex, { key, aspect, expect }] of contract.rules.entries()) {
    if (aspect === "presence" && expect === "required" &&
        !indexed.reference.byKey.has(key) && !indexed.candidate.byKey.has(key)) {
      emit(null, null, "presence", incomplete ? "unverified" : "mismatch", { ruleIndex });
    }
  }

  if (incomplete) emit(null, null, "coverage", "unverified");
  if (ariaChanged && reference.coverage.aria === "full" && candidate.coverage.aria === "full") {
    emit(null, null, "aria", "uncertain");
  }
  if (rasterAboveThreshold && reference.coverage.raster === "viewport" && candidate.coverage.raster === "viewport") {
    emit(null, null, "raster", "uncertain");
  }
  return {
    ...matching,
    ...summarizeParityFindings(findings),
    contractDigest: digest,
    coverage: { reference: reference.coverage, candidate: candidate.coverage },
    findings,
  };
}
