// SPDX-License-Identifier: MPL-2.0
import { randomUUID } from "node:crypto";
import { assertApi, BrowserApiError } from "./errors.mjs";
import { disposeHandles } from "./observation.mjs";
import { LIMITS } from "./protocol.mjs";
import { jsonBytes } from "./reply-size.mjs";
import { collectSemantic } from "./semantic-collection.mjs";
import { line } from "./semantic-render.mjs";
import { buildRedactor, collectionData, extractElements, redactNodes, signature, targetSignature } from "./semantic-view.mjs";

// find, relations and extract: bounded, declarative reads of one semantic view.
// They run on redacted text only, so a filter cannot be used to probe a secret.

const tables = new Set(["table", "grid", "treegrid"]);
const cells = new Set(["cell", "gridcell", "rowheader", "columnheader"]);
const maxCellText = 160;

const clip = (value, length) => {
  const characters = [...value];
  return characters.length > length ? `${characters.slice(0, length).join("")}…` : value;
};
const normalize = (value) => value.replace(/\s+/g, " ").trim();

function indexTree(nodes) {
  const byId = new Map(nodes.map((node) => [node.id, node]));
  const childrenOf = new Map();
  for (const node of nodes) {
    if (!childrenOf.has(node.parentId)) childrenOf.set(node.parentId, []);
    childrenOf.get(node.parentId).push(node);
  }
  const ancestors = (node) => {
    const chain = [];
    for (let current = byId.get(node.parentId); current; current = byId.get(current.parentId)) chain.unshift(current);
    return chain;
  };
  return { nodes, byId, childrenOf, children: (id) => childrenOf.get(id) ?? [], ancestors };
}

function descendants(tree, id) {
  const result = [];
  const stack = [...tree.children(id)].reverse();
  while (stack.length) {
    const node = stack.pop();
    result.push(node);
    for (const child of [...tree.children(node.id)].reverse()) stack.push(child);
  }
  return result;
}

// Lines of a result page. Ancestors, and the cells of a row, tell duplicates
// apart. Only nodes the query returns carry a ref.
function renderNodes(tree, items, { context, refOf, maxLabel }) {
  const wanted = new Set(items.map(({ id }) => id));
  const shown = new Set();
  const lines = [];
  let abbreviated = false;
  const add = (node) => {
    if (shown.has(node.id)) return;
    shown.add(node.id);
    const rendered = line(node, { depth: 0, indent: false, ref: wanted.has(node.id) ? refOf(node) : null, maxLabel });
    abbreviated ||= rendered.abbreviated;
    lines.push(rendered.text);
  };
  for (const node of items) {
    if (context) {
      for (const ancestor of tree.ancestors(node)) {
        add(ancestor);
        if (ancestor.role === "row") tree.children(ancestor.id).forEach(add);
      }
    }
    add(node);
  }
  return { fields: { text: lines.join("\n") }, abbreviated, keys: [...shown] };
}

function findPlan(tree, query, overflow) {
  if (query.rootKey !== undefined) {
    assertApi(tree.byId.has(Number(query.rootKey)), "STALE_VIEW", "rootKey is not in the current view.");
  }
  const scope = query.rootKey === undefined ? tree.nodes :
    [tree.byId.get(Number(query.rootKey)), ...descendants(tree, Number(query.rootKey))];
  const exact = query.exact ?? true;
  const wanted = query.name === undefined ? null : normalize(query.name);
  const ofRole = scope.filter((node) => query.role === undefined || node.role === query.role);
  const matches = ofRole.filter((node) => {
    if (wanted === null) return true;
    // Rows and cells have no accessible name of their own here, only a label.
    const name = normalize(node.name || node.label);
    return exact ? name === wanted : name.toLowerCase().includes(wanted.toLowerCase());
  });
  const reasons = [];
  if (overflow) reasons.push("scopeNodeLimit");
  if (wanted !== null && ofRole.some((node) => node.abbreviated)) reasons.push("abbreviatedNames");
  return {
    items: matches, reasons, status: "truncated",
    meta: { matchCount: matches.length, ...(reasons.length && { matchCountIsLowerBound: true }) },
    render: (page, options) => {
      const result = renderNodes(tree, page, { ...options, context: true });
      result.fields.matches = page.map(({ id }) => String(id));
      return result;
    },
  };
}

function relationsPlan(tree, query, overflow) {
  const node = tree.byId.get(Number(query.key));
  const reasons = overflow ? ["scopeNodeLimit"] : [];
  const render = (page, options) => renderNodes(tree, page, { ...options, context: false });
  if (query.relation === "path") {
    // Positions are only known when the whole scope was collected.
    const path = overflow ? null : [...tree.ancestors(node), node]
      .map((entry) => tree.children(entry.parentId).indexOf(entry) + 1).join(".");
    return { items: [], reasons, status: "unknown", meta: path === null ? {} : { path }, render: () => ({ fields: {} }) };
  }
  const items = query.relation === "parent" ? [tree.byId.get(node.parentId)].filter(Boolean) :
    query.relation === "children" ? tree.children(node.id) :
      tree.children(node.parentId).filter((sibling) => sibling.id !== node.id);
  // A missing parent is structural, so overflow cannot hide it.
  const incomplete = query.relation === "parent" ? [] : reasons;
  return { items, reasons: incomplete, status: "unknown", meta: { matchCount: items.length }, render };
}

function extractPlan(tree, query, overflow) {
  const table = tree.byId.get(Number(query.key));
  assertApi(tables.has(table.role), "INVALID_ARGUMENT", "extract requires the key of a table or grid.");
  const rows = [];
  const stack = [...tree.children(table.id)].reverse();
  while (stack.length) {
    const node = stack.pop();
    if (tables.has(node.role)) continue;
    if (node.role === "row") rows.push(node);
    else for (const child of [...tree.children(node.id)].reverse()) stack.push(child);
  }
  const cellsOf = (row) => tree.children(row.id).filter((node) => cells.has(node.role));
  const textOf = (cell) => normalize([cell, ...descendants(tree, cell.id)]
    .map((node) => node === cell ? node.label : node.name || node.label).filter(Boolean).join(" "));
  const isHeader = (row) => {
    const entries = cellsOf(row);
    return entries.length > 0 && entries.every((cell) => cell.role === "columnheader");
  };
  const headers = rows.filter(isHeader).flatMap(cellsOf);
  const columns = query.columns.map((column) => {
    if (typeof column === "number") return column;
    const found = new Set(headers.filter((cell) => textOf(cell) === normalize(column)).map((cell) => cell.column));
    assertApi(found.size === 1, found.size ? "AMBIGUOUS_TARGET" : "TARGET_NOT_FOUND",
      `${found.size} columns have the header "${column}"`);
    return [...found][0];
  });
  const data = rows.filter((row) => !isHeader(row));
  assertApi(rows.every((row) => cellsOf(row).every((cell) => cell.rowSpan === 1)), "UNSUPPORTED_TABLE",
    "Cells spanning several rows have no certain column. Read the table as a tree instead.");
  const items = data.slice(0, query.rows ?? data.length);
  const reasons = [];
  if (overflow) reasons.push("scopeNodeLimit");
  if (table.declaredRows > rows.length) reasons.push("unrenderedRows");
  if (items.some((row) => cellsOf(row).some((cell) => cell.abbreviated))) reasons.push("abbreviatedText");
  return {
    items, reasons, status: "truncated", meta: { columns: query.columns, rowCount: data.length },
    render: (page, { maxLabel }) => {
      let abbreviated = false;
      const values = page.map((row) => ({
        key: String(row.id),
        // null: the row has no cell in that column.
        values: columns.map((column) => {
          const cell = cellsOf(row).find((entry) => entry.column !== null && column >= entry.column && column < entry.column + entry.columnSpan);
          if (!cell) return null;
          const text = textOf(cell);
          const clipped = clip(text, maxLabel);
          abbreviated ||= clipped !== text;
          return clipped;
        }),
      }));
      return { fields: { rows: values }, abbreviated };
    },
  };
}

const PLANS = { find: findPlan, relations: relationsPlan, extract: extractPlan };

// The largest page of items that fits the byte budget, whole items only.
function paginate(plan, { offset, header, maxBytes, refOf }) {
  const cursor = `cursor-${randomUUID()}`;
  const build = (count, maxLabel) => {
    const page = plan.items.slice(offset, offset + count);
    const { fields, abbreviated, keys = page.map(({ id }) => id) } = plan.render(page, { refOf, maxLabel });
    const more = offset + count < plan.items.length;
    const reasons = [...plan.reasons, ...(abbreviated ? ["abbreviated"] : []), ...(more ? ["maxBytes"] : [])];
    const status = plan.reasons.length ? plan.status : abbreviated || more ? "truncated" : "complete";
    return { page, keys, result: { ...header, ...plan.meta, status, reasons, ...fields, ...(more && { nextCursor: cursor }) } };
  };
  const fits = ({ result }) => jsonBytes(result) <= maxBytes;
  const remaining = plan.items.length - offset;
  let best;
  for (const maxLabel of [maxCellText, 40]) {
    let low = remaining ? 1 : 0;
    let high = remaining;
    while (low <= high) {
      const middle = Math.floor((low + high) / 2);
      const candidate = build(middle, maxLabel);
      if (fits(candidate)) {
        best = candidate;
        low = middle + 1;
      } else high = middle - 1;
    }
    if (best) break;
  }
  if (!best) throw new BrowserApiError("VIEW_BUDGET_TOO_SMALL", "The result cannot fit its next item. Increase maxBytes or narrow the query.");
  return { ...best, cursor: best.result.nextCursor, nextOffset: offset + best.page.length };
}

export async function querySemantic(view, query, { sessionId, pageId, snapshotId, signal, secretValues, handles, fingerprints }) {
  const { epoch, latest, allocator } = view;
  view.check(epoch, signal);
  assertApi(allocator && latest?.snapshotId === snapshotId && latest.version === query.version &&
    [query.key, query.rootKey].every((key) => key === undefined || latest.keys.has(Number(key))),
  "STALE_VIEW", "The query must use the current semantic view, its version and its keys.");
  const { cursor, ...filters } = query;
  const queryKey = signature(filters);
  const continuation = view.queryCursor;
  assertApi(cursor === undefined || (continuation?.cursor === cursor && continuation.snapshotId === snapshotId &&
    continuation.queryKey === queryKey), "STALE_VIEW_CURSOR", "The cursor is obsolete or belongs to another query.");
  const { scope } = latest;
  let collection, extracted;
  try {
    collection = await view.page.evaluateHandle(collectSemantic, { allocate: allocator, scope, limit: LIMITS.maxViewScopeNodes });
    const data = await collectionData(collection);
    view.check(epoch, signal);
    assertApi(data.foundRoot && data.overflow === latest.overflow && signature(data.metadata) === latest.signature,
      "STALE_VIEW", "The semantic scope changed. Read a fresh view.");
    const { redact, secretCount } = await buildRedactor(view.page, secretValues, view.redactBasic);
    const { nodes, fingerprints: targets } = redactNodes(data, redact);
    const plan = PLANS[query.type](indexTree(nodes), query, data.overflow);
    const existing = new Map([...fingerprints].filter(([, value]) => value.semantic)
      .map(([ref, value]) => [value.semantic.id, ref]));
    const refOf = (node) => node.actionable ? existing.get(node.id) ?? `${snapshotId}:self-n${node.id}` : null;
    const header = { sessionId, pageId, snapshotId, version: latest.version, query: query.type };
    const page = paginate(plan, { offset: cursor === undefined ? 0 : continuation.offset, header, refOf,
      maxBytes: query.maxBytes ?? LIMITS.defaultViewBytes });
    // extract returns values only; its row keys resolve through self.
    const returned = query.type === "extract" ? [] : page.page;
    const missing = returned.filter((node) => node.actionable && !existing.has(node.id));
    assertApi(handles.size + missing.length <= LIMITS.maxNodes, "VIEW_HANDLE_LIMIT",
      "The snapshot already holds the maximum number of actionable refs. Read a fresh subtree.");
    const bindings = [];
    if (missing.length) {
      extracted = await extractElements(collection, data, missing.map(({ id }) => id));
      const current = await view.collect(allocator, scope,
        missing.map(({ id }) => ({ id, element: extracted.get(String(id)) })));
      view.check(epoch, signal);
      assertApi(current.targetsMatch && current.overflow === latest.overflow && signature(current.metadata) === latest.signature,
        "STALE_VIEW", "The elements changed while resolving their refs. Read a fresh view.");
      for (const { id, role, tag, name } of missing) {
        bindings.push({ ref: `${snapshotId}:self-n${id}`, element: extracted.get(String(id)),
          fingerprint: { role, tag, name, semantic: { id, epoch, scope, fingerprint: targets.get(id) } } });
        extracted.delete(String(id));
      }
    }
    // Keys a query names can be asked about next, like keys a view delivered.
    const commit = () => {
      for (const id of page.keys) latest.keys.add(id);
      if (page.cursor) view.queryCursor = { cursor: page.cursor, snapshotId, queryKey, offset: page.nextOffset };
    };
    return { epoch, secretCount, bindings, commit, result: page.result };
  } catch (error) {
    await view.forgetLostAllocator(allocator);
    throw error;
  } finally {
    await Promise.all([collection?.dispose().catch(() => {}), extracted && disposeHandles(extracted)]);
  }
}
