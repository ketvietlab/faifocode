// SPDX-License-Identifier: MPL-2.0
import { createHash } from "node:crypto";
import { assertApi } from "./errors.mjs";

const labelFields = ["screen", "referenceRevision", "candidateRevision", "state"];
const contractFields = new Set(["version", ...labelFields, "rules"]);
const expectations = new Map([
  ["presence", new Set(["required", "optional-extra", "review-rule"])],
  ["text", new Set(["exact", "variable"])],
]);

const label = (value) => typeof value === "string" && value.length >= 1 && value.length <= 64 &&
  !/[^A-Za-z0-9._-]/.test(value);
const plainObject = (value) => value !== null && typeof value === "object" &&
  Object.getPrototypeOf(value) === Object.prototype;
const requireValid = (condition, message) => assertApi(condition, "INVALID_PARAMS", message);

// Cursor and comparison options belong to the transport. Only the caller's
// expectations are included in this digest.
export function normalizeParityContract(input) {
  requireValid(plainObject(input) && Object.keys(input).every((key) => contractFields.has(key)),
    "Invalid design parity contract fields");
  requireValid(Object.hasOwn(input, "version") && input.version === 1, "Design parity contract version must be 1");
  requireValid(labelFields.every((key) => Object.hasOwn(input, key) && label(input[key])),
    "Design parity labels must be 1–64 ASCII letters, digits, dots, dashes or underscores");
  const rawRules = Object.hasOwn(input, "rules") ? input.rules : [];
  requireValid(Array.isArray(rawRules) && rawRules.length <= 64, "Design parity allows up to 64 rules");
  const byKeyAspect = new Map();
  for (const rule of rawRules) {
    requireValid(plainObject(rule) && Object.keys(rule).length === 3 &&
      ["key", "aspect", "expect"].every((key) => Object.hasOwn(rule, key)) &&
      label(rule.key) && expectations.get(rule.aspect)?.has(rule.expect),
    "Invalid design parity rule");
    const key = `${rule.key}/${rule.aspect}`;
    requireValid(!byKeyAspect.has(key), "Duplicate design parity key and aspect");
    byKeyAspect.set(key, { key: rule.key, aspect: rule.aspect, expect: rule.expect });
  }
  const rules = [...byKeyAspect.keys()].sort().map((key) => byKeyAspect.get(key));
  const contract = { version: 1, ...Object.fromEntries(labelFields.map((key) => [key, input[key]])), rules };
  const digest = createHash("sha256").update(JSON.stringify(contract)).digest("hex");
  return { contract, digest };
}
