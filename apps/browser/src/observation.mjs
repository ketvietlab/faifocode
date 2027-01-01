import { BrowserApiError } from "./errors.mjs";
import { BASIC_AUTH_TEXT_HEADROOM } from "./http-basic-auth.mjs";

export const INTERESTING_SELECTOR = [
  "a",
  "area",
  "button",
  "input",
  "select",
  "option",
  "textarea",
  "[role]",
  "[contenteditable='true']",
  "[tabindex]",
  "h1",
  "h2",
  "h3",
  "h4",
  "h5",
  "h6",
  "p",
  "label",
  "ul",
  "ol",
  "li",
  "img",
  "nav",
  "main",
  "aside",
  "header",
  "footer",
  "section",
  "article",
  "dialog",
  "details",
  "summary",
  "form",
  "table",
].join(",");

export const SECRET_INPUTS = [
  "input[type='password' i]",
  "input[autocomplete~='current-password' i]",
  "input[autocomplete~='new-password' i]",
  "input[autocomplete~='one-time-code' i]",
  "input[autocomplete^='cc-' i]",
].join(",");

// Runs in the page. It must stay self-contained because Playwright serializes
// the function source. The accessible-name order follows the broad shape of
// accname 1.2 (labelledby, aria-label, native label, content, title,
// placeholder); it is still a heuristic, not a browser accessibility tree.
export function descriptorScript(element, semantic = false, parity = null, extraReadChars = 0) {
  const normalize = (value) => String(parity ? parity.limit(value) : value ?? "").replace(/\s+/g, " ").trim();
  // Basic sessions pass a complete value or a placeholder to the worker.
  const bounded = (value, limit) => {
    if (extraReadChars) return value.length <= limit + extraReadChars ? value : "[redacted]";
    const clipped = value.slice(0, limit);
    return semantic ? clipped.replace(/[\ud800-\udbff]$/, "") : clipped;
  };
  if (!element.isConnected) return null;
  if (element.closest("[aria-hidden='true'], [inert]")) return null;
  const rect = element.getBoundingClientRect();
  const style = getComputedStyle(element);
  if (rect.width <= 0 || rect.height <= 0 || style.display === "none" || style.visibility !== "visible") {
    return null;
  }
  if (
    typeof element.checkVisibility === "function" &&
    !element.checkVisibility({ opacityProperty: true, visibilityProperty: true, contentVisibilityAuto: true })
  ) {
    return null;
  }

  const tag = element.tagName.toLowerCase();
  const inputType = tag === "input" ? (element.getAttribute("type") || "text").toLowerCase() : "";
  if (inputType === "hidden") return null;
  const insideSectioning = () => Boolean(element.parentElement?.closest("article, aside, main, nav, section"));
  const hasAuthorName = () =>
    element.hasAttribute("aria-label") || element.hasAttribute("aria-labelledby") || element.hasAttribute("title");

  const implicitRole = (() => {
    switch (tag) {
      case "a":
      case "area":
        return element.hasAttribute("href") ? "link" : "generic";
      case "button":
        return "button";
      case "textarea":
        return "textbox";
      case "select":
        return element.multiple || element.size > 1 ? "listbox" : "combobox";
      case "option":
        return "option";
      case "img":
        return element.getAttribute("alt") === "" ? "presentation" : "img";
      case "h1":
      case "h2":
      case "h3":
      case "h4":
      case "h5":
      case "h6":
        return "heading";
      case "nav":
        return "navigation";
      case "main":
        return "main";
      case "aside":
        return "complementary";
      case "header":
        return insideSectioning() ? "generic" : "banner";
      case "footer":
        return insideSectioning() ? "generic" : "contentinfo";
      case "form":
        return hasAuthorName() ? "form" : "generic";
      case "section":
        return hasAuthorName() ? "region" : "generic";
      case "article":
        return "article";
      case "dialog":
        return "dialog";
      case "details":
        return "group";
      case "summary":
        // Chromium exposes a details summary as its disclosure button.
        return element.parentElement?.tagName === "DETAILS" ? "button" : "generic";
      case "table":
        return "table";
      case "tr":
        return semantic ? "row" : "generic";
      case "td":
        return semantic ? "cell" : "generic";
      case "th":
        return semantic ? (element.scope === "row" || element.scope === "rowgroup" ? "rowheader" : "columnheader") : "generic";
      case "thead":
      case "tbody":
      case "tfoot":
        return semantic ? "rowgroup" : "generic";
      case "ul":
      case "ol":
        return "list";
      case "li":
        return "listitem";
      case "p":
        return "paragraph";
      case "input":
        switch (inputType) {
          case "checkbox":
            return "checkbox";
          case "radio":
            return "radio";
          case "range":
            return "slider";
          case "number":
            return "spinbutton";
          case "search":
            return element.hasAttribute("list") ? "combobox" : "searchbox";
          case "button":
          case "submit":
          case "reset":
          case "image":
            return "button";
          default:
            return element.hasAttribute("list") ? "combobox" : "textbox";
        }
      default:
        return "generic";
    }
  })();

  const focusable =
    element.tabIndex >= 0 || element.matches("a[href], button, input, select, textarea, summary, [contenteditable='true']");
  const roles = normalize(element.getAttribute("role")).split(" ").filter(Boolean);
  let role = (semantic ? roles.find((role) => semantic.roles.has(role)) : roles[0]) || implicitRole;
  if (role === "none" || role === "presentation") {
    if (!focusable) return null;
    role = implicitRole === "presentation" ? "img" : implicitRole;
  }

  const rootNode = element.getRootNode();
  const lookup = (id) =>
    (typeof rootNode.getElementById === "function" ? rootNode.getElementById(id) : null) ||
    document.getElementById(id);
  const textOf = parity?.textOf ?? (semantic ? semantic.textOf : (node) => normalize(node.innerText ?? node.textContent));
  const labelledBy = () => normalize(
    normalize(element.getAttribute("aria-labelledby"))
      .split(" ")
      .filter(Boolean)
      .map((id) => {
        const node = lookup(id);
        return node ? textOf(node) : "";
      })
      .join(" "),
  );
  const authorName = () => labelledBy() || normalize(element.getAttribute("aria-label")) || normalize(element.getAttribute("title"));
  const nameFromContent = new Set([
    "button", "cell", "checkbox", "columnheader", "gridcell", "heading", "link", "menuitem",
    "menuitemcheckbox", "menuitemradio", "option", "radio", "row", "rowheader", "switch", "tab",
    "tooltip", "treeitem",
  ]);
  const cellOrRow = semantic && ["cell", "gridcell", "row", "rowheader", "columnheader"].includes(role);
  const nameSources = [
    labelledBy,
    () => normalize(element.getAttribute("aria-label")),
    () => {
      if (["input", "select", "textarea", "meter", "progress", "output"].includes(tag) && element.labels?.length) {
        if (!parity) return normalize([...element.labels].map(textOf).join(" "));
        if (element.labels.length > 64) parity.markCut();
        return normalize(Array.from({ length: Math.min(64, element.labels.length) },
          (_, index) => textOf(element.labels[index])).join(" "));
      }
      if (tag === "input" && ["button", "submit", "reset"].includes(inputType)) {
        return normalize(element.getAttribute("value") || { submit: "Submit", reset: "Reset" }[inputType] || "");
      }
      if (tag === "img" || tag === "area" || inputType === "image") return normalize(element.getAttribute("alt"));
      if (tag === "table" && element.caption) return textOf(element.caption);
      return "";
    },
    () => (!cellOrRow && nameFromContent.has(role) ? textOf(element) : ""),
    () => normalize(element.getAttribute("title")),
    () =>
      ["textbox", "searchbox", "combobox", "spinbutton"].includes(role)
        ? normalize(element.getAttribute("placeholder") || element.getAttribute("aria-placeholder"))
        : "",
  ];
  let name = "";
  for (const source of nameSources) {
    name = source();
    if (name) break;
  }

  const states = [];
  const aria = (attribute) => element.getAttribute(`aria-${attribute}`);
  states.push(element.matches(":disabled") || aria("disabled") === "true" ? "disabled" : "enabled");
  if (element.matches(":checked") || aria("checked") === "true") states.push("checked");
  if (element.indeterminate || aria("checked") === "mixed") states.push("mixed");
  const disclosure = tag === "summary" && element.parentElement?.tagName === "DETAILS" ? element.parentElement : null;
  if (aria("expanded") === "true" || disclosure?.open === true) states.push("expanded");
  if (aria("expanded") === "false" || disclosure?.open === false) states.push("collapsed");
  if (aria("selected") === "true") states.push("selected");
  if (aria("pressed") === "true") states.push("pressed");
  if (aria("current") && aria("current") !== "false") states.push("current");
  if (element.matches(":required") || aria("required") === "true") states.push("required");
  const isTextEntry =
    tag === "textarea" ||
    (tag === "input" &&
      !["button", "checkbox", "color", "file", "image", "radio", "range", "reset", "submit"].includes(inputType));
  if ((isTextEntry && element.readOnly) || aria("readonly") === "true") states.push("readonly");
  if (aria("invalid") && aria("invalid") !== "false") states.push("invalid");
  if (element.getRootNode().activeElement === element) states.push("focused");

  const isField = tag === "input" || tag === "textarea" || tag === "select";
  const round = (number) => Math.round(number * 100) / 100;
  if (semantic) {
    // Cap data leaving the page. The flag distinguishes clipped evidence from a full label.
    const author = authorName();
    return {
      tag, role, name: bounded(name, 1024), author: bounded(author, 1024), states, focusable,
      abbreviated: name.length > 1024 || author.length > 1024,
      bounds: { x: rect.x, y: rect.y, width: rect.width, height: rect.height },
    };
  }
  const text = isField ? "" : parity ? textOf(element) : normalize(element.innerText);
  return {
    stableId:
      parity ? parity.stableId : element.getAttribute("data-canonical-id") ||
      element.getAttribute("data-testid") ||
      element.id ||
      null,
    tag,
    role,
    name: parity ? parity.clip(name, 200) : bounded(name, 200),
    ...(extraReadChars && name.length > 200 + extraReadChars && { nameWithheld: true }),
    ...(role === "heading" ? { level: Number(aria("level")) || Number(tag.slice(1)) || null } : {}),
    // Field text is never read: it would expose typed values.
    text: parity ? parity.clip(text, 300) : bounded(text, 300),
    states,
    bounds: {
      x: round(rect.x),
      y: round(rect.y),
      width: round(rect.width),
      height: round(rect.height),
    },
    clipped:
      rect.left < 0 ||
      rect.top < 0 ||
      rect.right > window.innerWidth ||
      rect.bottom > window.innerHeight,
    styles: {
      display: style.display,
      position: style.position,
      fontFamily: parity ? parity.limit(style.fontFamily) : style.fontFamily,
      fontSize: style.fontSize,
      fontWeight: style.fontWeight,
      lineHeight: style.lineHeight,
      letterSpacing: style.letterSpacing,
      color: style.color,
      backgroundColor: style.backgroundColor,
      borderTopWidth: style.borderTopWidth,
      borderTopColor: style.borderTopColor,
      borderRadius: style.borderRadius,
      opacity: style.opacity,
      overflowX: style.overflowX,
      overflowY: style.overflowY,
    },
  };
}

// Read the legacy descriptor again with the same bounds used for observation.
export const readLegacyDescriptor = new Function("element", "extraReadChars",
  `return (${descriptorScript.toString()})(element, false, null, extraReadChars);`);

// Playwright serializes page functions by source, so the descriptor is
// embedded into the collector's source here in Node. Nothing is evaluated from
// strings inside the page, which keeps this working under strict page CSP.
export function viewportVisibility(parentOf = (element) => element.parentElement ?? element.getRootNode()?.host ?? null) {
  // visibleOnly: the part of the viewport each element may paint into, after the clip of every
  // overflow ancestor between it and its containing blocks. Fixed elements escape their
  // ancestors' clips, and absolutely positioned ones escape those of non-positioned ancestors.
  const clips = new Map();
  const intersect = (a, b) => ({
    left: Math.max(a.left, b.left),
    top: Math.max(a.top, b.top),
    right: Math.min(a.right, b.right),
    bottom: Math.min(a.bottom, b.bottom),
  });
  const viewport = { left: 0, top: 0, right: window.innerWidth, bottom: window.innerHeight };
  const styles = new Map();
  const styleOf = (element) => {
    let style = styles.get(element);
    if (!style) {
      const computed = getComputedStyle(element);
      style = { position: computed.position, overflowX: computed.overflowX, overflowY: computed.overflowY };
      styles.set(element, style);
    }
    return style;
  };
  // Overflow on <html>, or on <body> while <html> has none, applies to the viewport instead.
  const html = document.documentElement;
  const htmlOverflows = styleOf(html).overflowX !== "visible" || styleOf(html).overflowY !== "visible";
  const clipsContent = (element) =>
    element !== html && (element !== document.body || htmlOverflows);
  const clipFor = (element) => {
    let area = viewport;
    let skipStatic = false;
    for (let current = element; current; current = parentOf(current)) {
      const style = styleOf(current);
      if (current !== element) {
        const positioned = style.position !== "static";
        if (!skipStatic || positioned) {
          if ((style.overflowX !== "visible" || style.overflowY !== "visible") && clipsContent(current)) {
            let rect = clips.get(current);
            if (!rect) {
              rect = current.getBoundingClientRect();
              clips.set(current, rect);
            }
            area = intersect(area, {
              left: style.overflowX === "visible" ? -Infinity : rect.left,
              right: style.overflowX === "visible" ? Infinity : rect.right,
              top: style.overflowY === "visible" ? -Infinity : rect.top,
              bottom: style.overflowY === "visible" ? Infinity : rect.bottom,
            });
          }
          if (positioned) skipStatic = false;
        }
      }
      if (style.position === "fixed") break;
      if (style.position === "absolute") skipStatic = true;
    }
    return area;
  };
  return (element, bounds, entire = false) => {
    const area = clipFor(element);
    const visible = intersect(area, {
      left: bounds.x,
      top: bounds.y,
      right: bounds.x + bounds.width,
      bottom: bounds.y + bounds.height,
    });
    if (entire) return visible.left === bounds.x && visible.top === bounds.y &&
      visible.right === bounds.x + bounds.width && visible.bottom === bounds.y + bounds.height;
    return visible.right > visible.left && visible.bottom > visible.top;
  };
}

const COLLECT_NODES = new Function(
  "options",
  `const describe = ${descriptorScript.toString()};
  const inView = options.visibleOnly && (${viewportVisibility.toString()})();
  const elements = [];
  const descriptors = [];
  let visibleNodeCount = 0;
  // Open shadow roots are included, matching the engine's CSS locator. A root is part of its
  // own observation, and an excluded element takes its whole subtree with it.
  const excluded = (element) => Boolean(options.exclude) && element.matches(options.exclude);
  const insideExcluded = (element) => {
    for (let current = element; current; current = current.parentElement ?? current.getRootNode()?.host ?? null) {
      if (excluded(current)) return true;
    }
    return false;
  };
  const seen = new Set();
  const visit = (element) => {
    if (seen.has(element) || excluded(element)) return;
    seen.add(element);
    if (element.matches(options.selector)) {
      const descriptor = describe(element, false, null, options.extraReadChars);
      if (descriptor && (!options.visibleOnly || inView(element, descriptor.bounds))) {
        visibleNodeCount += 1;
        if (descriptors.length < options.limit) {
          if (options.keepHandles) elements.push(element);
          descriptors.push(descriptor);
        }
      }
    }
    for (const child of element.shadowRoot?.children ?? []) visit(child);
    for (const child of element.children) visit(child);
  };
  for (const root of options.roots) if (!insideExcluded(root)) visit(root);
  return { elements, descriptors, visibleNodeCount };`,
);

const COLLECT_EVIDENCE = new Function(
  "roots", "options",
  `const collect = ${COLLECT_NODES.toString()};
  const rect = roots.length === 1 ? roots[0].getBoundingClientRect() : null;
  const rootBounds = rect && { x: rect.x, y: rect.y };
  return { ...collect({ ...options, roots, keepHandles: false }), rootCount: roots.length, rootBounds };`,
);

const escapeRegExp = (value) => value.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");

export async function collectSecretValues(page) {
  const values = await Promise.all(
    page.frames().map((frame) =>
      frame.locator(SECRET_INPUTS).evaluateAll((elements) => elements.map((element) => element.value)).catch(() => []),
    ),
  );
  return [...new Set(values.flat().filter((value) => typeof value === "string" && value.length > 0))]
    .sort((left, right) => right.length - left.length);
}

// The engine ARIA snapshot renders textbox values, including password fields.
export function redactSecrets(text, secrets) {
  let redacted = text;
  for (const secret of secrets) {
    if (secret.length >= 4) {
      redacted = redacted.split(secret).join("[redacted]");
    } else {
      redacted = redacted.replace(
        new RegExp(`(:\\s*)"?${escapeRegExp(secret)}"?\\s*$`, "gm"),
        "$1[redacted]",
      );
    }
  }
  return redacted;
}

export async function assertValidSelector(page, selector, name) {
  const valid = await page.evaluate((value) => {
    try {
      document.createDocumentFragment().querySelector(value);
      return true;
    } catch {
      return false;
    }
  }, selector);
  if (!valid) throw new BrowserApiError("INVALID_ARGUMENT", `${name} is not a valid CSS selector`);
}

// How many matches of rootSelector get an accessibility snapshot of their own.
const MAX_ARIA_ROOTS = 20;

async function collectLegacyNodes(page, locator, options) {
  const roots = await locator.elementHandles();
  try {
    if (roots.length === 0) return { rootCount: 0 };
    // Bounds are relative to a single root, otherwise to the viewport.
    const rootBounds = roots.length === 1 ? await roots[0].boundingBox() : null;
    const collection = await page.evaluateHandle(COLLECT_NODES, { ...options, roots, keepHandles: true });
    try {
      const data = await collection.evaluate(({ descriptors, visibleNodeCount }) => ({ descriptors, visibleNodeCount }));
      return { ...data, elementHandles: await observedElements(collection), rootCount: roots.length, rootBounds };
    } finally {
      await collection.dispose().catch(() => {});
    }
  } finally {
    await Promise.all(roots.map((root) => root.dispose().catch(() => {})));
  }
}

export async function observedElements(collection) {
  const elements = await collection.getProperty("elements");
  try {
    return [...(await elements.getProperties()).entries()]
      .filter(([key]) => /^\d+$/.test(key))
      .sort(([left], [right]) => Number(left) - Number(right))
      .map(([, handle]) => handle);
  } finally {
    await elements.dispose().catch(() => {});
  }
}

export function bindDescriptors(descriptors, rootBounds, snapshotId, keepHandles, elementHandles) {
  const nodes = [];
  const handles = new Map();
  const fingerprints = new Map();
  descriptors.forEach((descriptor, index) => {
    if (rootBounds) {
      descriptor.bounds.x = Math.round((descriptor.bounds.x - rootBounds.x) * 100) / 100;
      descriptor.bounds.y = Math.round((descriptor.bounds.y - rootBounds.y) * 100) / 100;
    }
    const ref = `${snapshotId}:${keepHandles ? "n" : "e"}${index + 1}`;
    const { nameWithheld } = descriptor;
    delete descriptor.nameWithheld;
    descriptor.ref = ref;
    nodes.push(descriptor);
    if (keepHandles) {
      handles.set(ref, elementHandles[index].asElement() ?? elementHandles[index]);
      fingerprints.set(ref, { tag: descriptor.tag, role: descriptor.role, name: descriptor.name, ...(nameWithheld && { nameWithheld }) });
    }
  });
  return { nodes, handles, fingerprints };
}

export async function observePage(
  page,
  snapshotId,
  { maxNodes, maxAriaChars, rootSelector, excludeSelector, visibleOnly = false, secretValues = [], redactBasic, keepHandles = true, parity } = {},
) {
  if (parity) {
    const { observeParityPage } = await import("./parity-observation.mjs");
    return observeParityPage(page, snapshotId, {
      maxNodes, maxAriaChars, rootSelector, excludeSelector, secretValues, ...parity,
    });
  }
  if (rootSelector !== undefined) await assertValidSelector(page, rootSelector, "rootSelector");
  if (excludeSelector !== undefined) await assertValidSelector(page, excludeSelector, "excludeSelector");
  const locator = page.locator(`css=${rootSelector ?? "body"}`);
  // Matching, visibility filtering and the node limit run in one page call, so
  // the element list is consistent and only kept nodes receive handles.
  const options = {
    selector: INTERESTING_SELECTOR,
    exclude: excludeSelector ?? null,
    limit: maxNodes,
    visibleOnly,
    extraReadChars: redactBasic ? BASIC_AUTH_TEXT_HEADROOM : 0,
  };
  const { descriptors, visibleNodeCount, elementHandles, rootCount, rootBounds } = keepHandles
    ? await collectLegacyNodes(page, locator, options)
    : await locator.evaluateAll(COLLECT_EVIDENCE, options);
  if (rootCount === 0) {
    throw new BrowserApiError("OBSERVATION_ROOT_NOT_FOUND", "Observation root was not found", { rootSelector });
  }

  const { nodes, handles, fingerprints } =
    bindDescriptors(descriptors, rootBounds, snapshotId, keepHandles, elementHandles);

  const secrets = [...(await collectSecretValues(page)), ...secretValues];
  // The engine's accessibility snapshot cannot leave parts out, so there is none with exclude.
  let rawAria = null;
  if (excludeSelector === undefined) {
    const parts = await Promise.all(
      Array.from({ length: Math.min(rootCount, MAX_ARIA_ROOTS) }, (_, index) => locator.nth(index).ariaSnapshot().catch(() => null)),
    );
    rawAria = parts.every((part) => part === null) ? null : parts.filter(Boolean).join("\n");
  }
  const ariaSnapshotFull = rawAria === null ? null : redactSecrets(redactBasic?.(rawAria) ?? rawAria, secrets);
  if (redactBasic) {
    for (const node of nodes) {
      node.name = redactBasic(node.name).slice(0, 200);
      node.text = redactBasic(node.text).slice(0, 300);
      if (typeof node.stableId === "string") node.stableId = redactBasic(node.stableId);
    }
  }
  return {
    nodes,
    handles,
    fingerprints,
    ariaSnapshotFull,
    ariaSnapshot: ariaSnapshotFull === null ? null : ariaSnapshotFull.slice(0, maxAriaChars),
    ariaSnapshotTruncated: (ariaSnapshotFull?.length ?? 0) > maxAriaChars,
    truncated: visibleNodeCount > nodes.length,
    visibleNodeCount,
    subframeCount: Math.max(0, page.frames().length - 1),
  };
}

export async function disposeHandles(handles) {
  await Promise.all([...handles.values()].map((handle) => handle.dispose().catch(() => {})));
}
