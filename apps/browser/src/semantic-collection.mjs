import { descriptorScript, INTERESTING_SELECTOR, viewportVisibility } from "./observation.mjs";

export const ALLOCATOR_FACTORY = "__faifocodeCreateSemanticAllocator";

const ARIA_ROLES = [
  "alert", "alertdialog", "application", "article", "banner", "button", "caption", "cell", "checkbox", "code",
  "columnheader", "combobox", "complementary", "contentinfo", "definition", "deletion", "dialog", "directory",
  "document", "emphasis", "feed", "figure", "form", "generic", "grid", "gridcell", "group", "heading", "img",
  "insertion", "link", "list", "listbox", "listitem", "log", "main", "marquee", "math", "menu", "menubar",
  "menuitem", "menuitemcheckbox", "menuitemradio", "meter", "navigation", "none", "note", "option", "paragraph",
  "presentation", "progressbar", "radio", "radiogroup", "region", "row", "rowgroup", "rowheader", "scrollbar",
  "search", "searchbox", "separator", "slider", "spinbutton", "status", "strong", "subscript", "suggestion",
  "superscript", "switch", "tab", "table", "tablist", "tabpanel", "term", "textbox", "time", "timer", "toolbar",
  "tooltip", "tree", "treegrid", "treeitem",
];

// A document init script runs before its own scripts, including in new popups.
// The global can create independent allocators. Only the worker holds its own.
export function installSemanticAllocator(name) {
  if (window !== window.top) return;
  const NativeWeakMap = WeakMap;
  const get = Function.call.bind(NativeWeakMap.prototype.get);
  const set = Function.call.bind(NativeWeakMap.prototype.set);
  const nodeType = Function.call.bind(Object.getOwnPropertyDescriptor(Node.prototype, "nodeType").get);
  const isConnected = Function.call.bind(Object.getOwnPropertyDescriptor(Node.prototype, "isConnected").get);
  Object.defineProperty(window, name, {
    value: () => {
      const ids = new NativeWeakMap();
      let lastId = 0;
      return (element, create) => {
        if (nodeType(element) !== 1 || !isConnected(element)) return undefined;
        let id = get(ids, element);
        if (id === undefined && create === true) {
          id = ++lastId;
          set(ids, element, id);
        }
        return id;
      };
    },
    enumerable: false,
    writable: false,
    configurable: false,
  });
}

export function acquireSemanticAllocator(name) {
  // The context registered the init script before any pages existed. A missing
  // property is an error, never a request to build an allocator from live globals.
  const factory = window[name];
  if (typeof factory !== "function") throw new Error("Semantic allocator was not initialized");
  return factory();
}

// This function is serialized with the trusted descriptor and viewport helpers
// below. It returns one record holding both the descriptor and its DOM object.
function collect({ allocate, scope, limit, targets = [], metadataOnly = false, extraReadChars = 0 }, describe, viewportVisibility, selector, knownRoles) {
  const roles = new Set(knownRoles);
  const cellRoles = new Set(["cell", "gridcell", "rowheader", "columnheader"]);
  const proseRoles = new Set(["alert", "article", "code", "definition", "listitem", "log", "note", "paragraph", "status", "term", "timer"]);
  const controlRoles = new Set([
    "button", "checkbox", "combobox", "link", "listbox", "menuitem", "menuitemcheckbox", "menuitemradio",
    "option", "radio", "scrollbar", "searchbox", "slider", "spinbutton", "switch", "tab", "textbox", "treeitem",
  ]);
  const isExcluded = (element) => element.matches("[aria-hidden='true'], [inert]") ||
    (scope.excludeSelector !== null && element.matches(scope.excludeSelector));
  const composedParent = (element) => element.assignedSlot ?? element.parentElement ?? element.getRootNode().host ?? null;
  const inView = scope.visibleOnly && viewportVisibility(composedParent);
  const records = [];
  const included = new Set();
  const semanticElements = new Set();
  const visited = new Set();
  const rootSelector = scope.rootSelector;
  const normalize = (value) => value.replace(/\s+/g, " ").trim();
  const children = (element) => {
    if (element.localName === "slot") {
      const assigned = element.assignedNodes({ flatten: true });
      if (assigned.length) return assigned;
    }
    return (element.shadowRoot ?? element).childNodes;
  };
  const safeText = (element, stopAtSemantic = false) => {
    let parent = element;
    while (parent) {
      if (isExcluded(parent)) return { text: "", limited: false };
      parent = composedParent(parent);
    }
    let text = "";
    let separated = false;
    const stack = [{ nodes: children(element), at: 0 }];
    while (stack.length) {
      const frame = stack.at(-1);
      if (frame.at >= frame.nodes.length) {
        stack.pop();
        if (frame.block) separated = true;
        continue;
      }
      const child = frame.nodes[frame.at++];
      if (child.nodeType === 3) {
        if (!child.data) continue;
        const space = separated && text && !/\s$/.test(text) && !/^\s/.test(child.data) ? " " : "";
        const remaining = 1024 + extraReadChars - text.length - space.length;
        if (child.data.length > remaining) {
          if (extraReadChars) return { text: "[redacted]", limited: true };
          return { text: normalize(text + space + child.data.slice(0, Math.max(0, remaining)).replace(/[\ud800-\udbff]$/, "")), limited: true };
        }
        text += space + child.data;
        separated = false;
        continue;
      }
      if (child.nodeType !== 1 || isExcluded(child) ||
          child.matches("script,style,template,noscript,input,select,textarea,iframe,frame")) continue;
      const { display, visibility } = getComputedStyle(child);
      if (display === "none" || visibility !== "visible") continue;
      if (display !== "contents" && typeof child.checkVisibility === "function" &&
          !child.checkVisibility({ opacityProperty: true, contentVisibilityAuto: true, visibilityProperty: true })) continue;
      if (child.localName === "br") {
        separated = true;
        continue;
      }
      // Inline markup can split a single word across text nodes. A block box
      // separates its text from the surrounding inline flow.
      const block = display !== "contents" && !display.startsWith("inline") && !display.startsWith("ruby");
      separated ||= block;
      if (!stopAtSemantic || !semanticElements.has(child)) stack.push({ nodes: children(child), at: 0, block });
    }
    return { text: normalize(text), limited: text.length > 1024 };
  };
  const promote = (candidate) => {
    const missing = [];
    for (let current = candidate; current && !included.has(current.element); current = current.parent) missing.push(current);
    for (let index = missing.length - 1; index >= 0 && records.length <= limit; index--) {
      const record = missing[index];
      record.id = allocate(record.element, true);
      records.push(record);
      included.add(record.element);
    }
  };
  let visibleNodeCount = 0;
  let foundRoot = false;
  // Keep one frame per composed DOM ancestor, rather than queueing wide sibling
  // lists before we know if they fit in the semantic node cap.
  const stack = [{ nodes: [document.documentElement], at: 0, inScope: false, active: false, parent: null }];
  while (stack.length && records.length <= limit) {
    const frame = stack.at(-1);
    if (frame.at >= frame.nodes.length) {
      stack.pop();
      continue;
    }
    const element = frame.nodes[frame.at++];
    if (!element || element.nodeType !== 1 || visited.has(element) || isExcluded(element)) continue;
    visited.add(element);
    if (element.matches("script, style, template, noscript, iframe, frame")) continue;
    const inScope = frame.inScope || element.matches(rootSelector);
    const active = frame.active || (inScope && (scope.rootKey === null || allocate(element, false) === scope.rootKey));
    if (active) foundRoot = true;
    let parent = frame.parent;
    if (active && element.matches(selector)) {
      let textLimited = false;
      const descriptor = describe(element, { roles, textOf: (node) => {
        const result = safeText(node);
        textLimited ||= result.limited;
        return result.text;
      } }, null, extraReadChars);
      if (descriptor) {
        const actionable = descriptor.focusable || controlRoles.has(descriptor.role) || element.isContentEditable;
        const retain = actionable || (descriptor.role !== "generic" &&
          (descriptor.role !== "rowgroup" || descriptor.author) &&
          (descriptor.role !== "group" || descriptor.author || element.localName === "details"));
        if (retain) {
          semanticElements.add(element);
          const visible = !inView || inView(element, descriptor.bounds);
          parent = { parent, descriptor, element, actionable: actionable && visible, visible, textLimited };
          if (visible) {
            promote(parent);
            visibleNodeCount++;
          }
        }
      }
    }
    stack.push({ nodes: children(element), at: 0, inScope, active, parent });
  }
  const overflow = records.length > limit;
  if (overflow) records.pop();

  // Table position comes from the DOM, so a hidden cell still occupies its column.
  const tableCells = "td, th, [role='cell'], [role='gridcell'], [role='rowheader'], [role='columnheader']";
  const rowColumns = new Map();
  const columnsOf = (row) => {
    let columns = rowColumns.get(row);
    if (columns) return columns;
    columns = new Map();
    let next = 1;
    for (const child of row.children) {
      if (!child.matches(tableCells)) continue;
      const column = Number(child.getAttribute("aria-colindex")) || next;
      next = column + (child.colSpan || Number(child.getAttribute("aria-colspan")) || 1);
      columns.set(child, column);
    }
    rowColumns.set(row, columns);
    return columns;
  };
  const captured = [];
  const metadata = [];
  for (const { id, parent, descriptor, element, actionable, visible, textLimited } of records) {
    const { tag, role, name, author, states } = descriptor;
    const cell = cellRoles.has(role);
    const row = role === "row";
    const residual = visible && (proseRoles.has(role) || (cell && !author)) ? safeText(element, true) : null;
    const proseLabel = residual?.text === name ? "" : residual?.text ?? "";
    const label = visible ? (cell || row ? author || residual?.text || "" : proseLabel) : "";
    // Off-viewport ancestors supply structure only. Raw descriptors and DOM
    // objects never leave the worker's collection unless a handle is requested.
    const outerParent = parent === null ? composedParent(element) : null;
    const node = {
      id, parentId: parent?.id ?? null, tag, role,
      outerParentId: outerParent ? allocate(outerParent, true) : null,
      name: visible && !cell && !row ? name : "",
      label, states: visible ? states : [], actionable, visible,
      abbreviated: visible && (descriptor.abbreviated || textLimited || residual?.limited === true),
    };
    if (cell && element.parentElement) {
      node.column = columnsOf(element.parentElement).get(element) ?? null;
      node.columnSpan = element.colSpan || Number(element.getAttribute("aria-colspan")) || 1;
      node.rowSpan = element.rowSpan ?? (Number(element.getAttribute("aria-rowspan")) || 1);
    }
    // A virtualized table declares more rows than it renders.
    const declaredRows = Number(element.getAttribute("aria-rowcount"));
    if (declaredRows) node.declaredRows = declaredRows;
    metadata.push(node);
    if (!metadataOnly) captured.push({ node, element });
  }
  let targetsMatch = true;
  for (let index = 0; index < targets.length; index++) {
    const { id, element } = targets[index];
    if (allocate(element, false) !== id) targetsMatch = false;
  }
  return { captured, metadata, visibleNodeCount, overflow, foundRoot, targetsMatch };
}

export const collectSemantic = new Function(
  "options",
  `return (${collect.toString()})(options, ${descriptorScript.toString()}, ${viewportVisibility.toString()},
    ${JSON.stringify(`${INTERESTING_SELECTOR},tr,td,th,thead,tbody,tfoot,[aria-label],[aria-labelledby]`)}, ${JSON.stringify(ARIA_ROLES)});`,
);
