import { BrowserApiError } from "./errors.mjs";
import { LIMITS } from "./protocol.mjs";
import { jsonBytes } from "./reply-size.mjs";

function fitPrefix(report, field, values, truncatedField, total, maxBytes) {
  for (const value of values) {
    const items = report[field];
    items.push(value);
    report[truncatedField] = items.length < total;
    if (jsonBytes(report) <= maxBytes) continue;
    items.pop();
    report[truncatedField] = true;
    break;
  }
}

export function comparisonReport(result, { detail, maxBytes = detail === "summary" ? LIMITS.defaultViewBytes : undefined }) {
  if (maxBytes === undefined) return result;

  const { findings, matching, ...report } = result;
  if (findings) {
    report.findings = [];
    report.findingsTruncated = result.findingsTotal > 0;
  }
  if (matching) {
    report.matching = [];
    report.matchingTruncated = matching.length > 0;
  }
  if (jsonBytes(report) > maxBytes && report.policy) {
    delete report.policy;
    report.policyTruncated = true;
  }
  if (jsonBytes(report) > maxBytes && report.raster?.diffPath) {
    const { diffPath, ...raster } = report.raster;
    report.raster = { ...raster, diffPathTruncated: true };
  }
  if (jsonBytes(report) > maxBytes) {
    throw new BrowserApiError("INVALID_ARGUMENT", "Comparison response metadata exceeds maxBytes");
  }
  if (detail !== "summary") {
    if (findings) fitPrefix(report, "findings", findings, "findingsTruncated", result.findingsTotal, maxBytes);
    if (matching) fitPrefix(report, "matching", matching, "matchingTruncated", matching.length, maxBytes);
  }
  return report;
}
