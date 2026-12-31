// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import fs from "node:fs";
import { createRequire } from "node:module";
import path from "node:path";

export const utf8 = (value) => Buffer.byteLength(value, "utf8");
export const wireBytes = (message) => utf8(JSON.stringify(message) + "\n");

export function loadTokenizer(prefix) {
  if (!prefix) return null;
  const name = "js-tiktoken";
  const version = "1.0.21";
  const encoding = "cl100k_base";
  const packageRoot = path.resolve(prefix, "node_modules", name);
  const metadata = JSON.parse(fs.readFileSync(path.join(packageRoot, "package.json"), "utf8"));
  assert.equal(metadata.version, version);
  const require = createRequire(path.resolve(prefix, "package.json"));
  const { Tiktoken } = require("js-tiktoken/lite");
  const tokenizer = new Tiktoken(require("js-tiktoken/ranks/cl100k_base"));
  return { info: { name, version, encoding }, count: (text) => tokenizer.encode(text, [], []).length };
}

export function measureText(parts, tokenizer) {
  return {
    bytes: parts.reduce((sum, part) => sum + utf8(part), 0),
    tokens: tokenizer ? parts.reduce((sum, part) => sum + tokenizer.count(part), 0) : null,
  };
}

// The scripted text client reads the JSON text block. The dual client also retains the
// JSON representation provided by MCP. Check that both lead to the same workflow input.
export function consume(result) {
  const text = result.content.filter((block) => block.type === "text").map((block) => block.text);
  const textPayload = text.find((block) => block.startsWith("{"));
  if (textPayload === undefined && result.isError && result.structuredContent === undefined) {
    return { payload: { message: text.join("\n") }, text };
  }
  assert.ok(textPayload, "Missing JSON text payload");
  const payload = JSON.parse(textPayload);
  assert.deepEqual(result.structuredContent, payload);
  return { payload, text };
}

function measureImage(block) {
  assert.equal(block.mimeType, "image/png");
  const bytes = Buffer.from(block.data, "base64");
  assert.equal(bytes.subarray(0, 8).toString("hex"), "89504e470d0a1a0a");
  assert.equal(bytes.subarray(12, 16).toString("ascii"), "IHDR");
  return { imageCount: 1, pngBytes: bytes.length, base64Bytes: utf8(block.data),
    pixels: bytes.readUInt32BE(16) * bytes.readUInt32BE(20) };
}

const imageFields = ["imageCount", "pngBytes", "base64Bytes", "pixels"];

export function measureCall(args, result, wire, tokenizer) {
  const { payload, text } = consume(result);
  const resultText = measureText(text, tokenizer);
  const structured = measureText(result.structuredContent === undefined
    ? [] : [JSON.stringify(result.structuredContent)], tokenizer);
  const input = measureText([JSON.stringify(args)], tokenizer);
  const images = result.content.filter((block) => block.type === "image").map(measureImage);
  return {
    payload,
    metrics: {
      calls: 1,
      argumentBytes: input.bytes, textBytes: resultText.bytes, structuredBytes: structured.bytes,
      argumentTokens: input.tokens, textTokens: resultText.tokens, structuredTokens: structured.tokens,
      ...sumFields(images, imageFields),
      ...wire,
      errors: Number(result.isError === true),
    },
  };
}

function sumFields(rows, fields) {
  return Object.fromEntries(fields.map((key) => [
    key, rows.some((row) => row[key] === null) ? null : rows.reduce((sum, row) => sum + (row[key] ?? 0), 0),
  ]));
}

const fields = ["calls", "argumentBytes", "textBytes", "structuredBytes", ...imageFields,
  "argumentTokens", "textTokens", "structuredTokens", "requestBytes", "responseBytes", "errors", "resets",
  "sameDocumentResets", "continuations", "recoveries", "observations", "nestedObservations"];

export function rollup(rows) {
  return { ...sumFields(rows, fields), rpcMs: rows.reduce((sum, row) => sum + row.rpcMs, 0) };
}

function distribution(values) {
  const ordered = [...values].sort((a, b) => a - b);
  const middle = Math.floor(ordered.length / 2);
  const median = ordered.length % 2 ? ordered[middle] : (ordered[middle - 1] + ordered[middle]) / 2;
  return { median: Number(median.toFixed(3)), p95: Number(ordered[Math.ceil(ordered.length * 0.95) - 1].toFixed(3)) };
}

export function summarize(trials, schemaRows) {
  const schemaBytes = schemaRows.reduce((sum, entry) => sum + entry.inputSchemaBytes, 0);
  const schemaTokens = schemaRows[0].inputSchemaTokens === null
    ? null : schemaRows.reduce((sum, entry) => sum + entry.inputSchemaTokens, 0);
  const totals = trials.map((trial) => {
    const metrics = rollup(trial);
    const wireBytes = metrics.requestBytes + metrics.responseBytes;
    const textOnlyBytes = schemaBytes + metrics.argumentBytes + metrics.textBytes;
    const textOnlyTokens = schemaTokens === null ? null : schemaTokens + metrics.argumentTokens + metrics.textTokens;
    return {
      ...metrics, wireBytes, textOnlyBytes, dualBytes: textOnlyBytes + metrics.structuredBytes,
      textOnlyTokens, dualTokens: textOnlyTokens === null ? null : textOnlyTokens + metrics.structuredTokens,
    };
  });
  const byTool = Object.fromEntries(schemaRows.flatMap(({ name }) => {
    const rows = trials.flat().filter((row) => row.name === name);
    return rows.length ? [[name, {
      ...sumFields(rows, fields),
      rpcMsPerCall: distribution(rows.map((row) => row.rpcMs)),
    }]] : [];
  }));
  assert.equal(trials.length > 0, true);
  return {
    trials: trials.length,
    schemaBytes, schemaTokens,
    totals: Object.fromEntries(Object.keys(totals[0]).map((key) => [
      key, totals[0][key] === null ? null : distribution(totals.map((row) => row[key])),
    ])),
    byTool,
  };
}
