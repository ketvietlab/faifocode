// SPDX-License-Identifier: MPL-2.0
import { layoutMeasurement } from "./parity-layout.mjs";
import { watchParityCapture } from "./parity-stability.mjs";

export const PARITY_LIMITS = Object.freeze({
  visited: 4096, depth: 64, records: 1000, bytes: 1024 * 1024, deadlineMs: 2000,
});

// Serialized with the layout and legacy descriptor helpers. A single DOM visit
// supplies both projections and the ordinary action-handle prefix.
function collectParity(options, describe, viewportVisibility, measure, watch) {
  const roots = document.querySelectorAll(options.root);
  if (roots.length !== 1) return { data: { rootCount: roots.length } };
  const root = roots[0];
  if (options.exclude && root.closest(options.exclude)) return { data: { rootExcluded: true } };
  const { limits } = options;
  const reasons = new Set();
  const visit = new Map();
  let clipLimit = root;
  for (let depth = 0; depth < limits.depth && clipLimit.parentElement; depth++) {
    clipLimit = clipLimit.parentElement;
  }
  if (clipLimit.parentElement) reasons.add("depthLimit");
  const clipParent = (element) => element === clipLimit ? null : element.parentElement;
  const inView = viewportVisibility(clipParent);
  const excluded = (element) => Boolean(options.exclude && element.matches(options.exclude));
  const field = "input,select,textarea,script,style,template,noscript";
  const embedded = "iframe,frame,object,embed,canvas,video,audio";
  const visibilityOptions = { opacityProperty: true, visibilityProperty: true, contentVisibilityAuto: true };
  const secrets = new Set();
  let secretChars = 0;
  let redactionLimited = false;
  const records = [];
  const descriptors = [];
  const elements = [];
  const samples = [];
  const stability = watch(root, options.root, excluded, samples, options.remainingMs);

  try {
    const rootRect = root.getBoundingClientRect();
    let visited = 0;
    let ariaSourceChars = 0;
    let ariaChildWork = 0;
    let ariaLimited = false;
    const ariaAttributes = ["aria-label", "aria-description", "aria-labelledby", "aria-describedby",
      "aria-valuetext", "title", "alt", "placeholder", "aria-placeholder"];
    function countAriaSource(element) {
      if (options.exclude || ariaLimited) return;
      const tag = element.localName;
      if (tag === "input" || tag === "textarea" || tag === "select") {
        ariaSourceChars += String(element.value ?? "").length;
      }
      for (const name of ariaAttributes) ariaSourceChars += element.getAttribute(name)?.length ?? 0;
      for (let child = element.firstChild; child; child = child.nextSibling) {
        if (++ariaChildWork > limits.visited * 8 || ariaSourceChars > limits.bytes) {
          ariaLimited = true;
          return;
        }
        if (child.nodeType === 3) ariaSourceChars += child.length;
      }
      ariaLimited = ariaSourceChars > limits.bytes;
    }
    function walk(element, depth, parent) {
      if (visited === limits.visited) {
        reasons.add("traversalLimit");
        return false;
      }
      visited++;
      if (excluded(element)) return true;
      if (depth > limits.depth) {
        reasons.add("depthLimit");
        return true;
      }
      if (element.matches(options.secretSelector)) {
        const value = String(element.value ?? "");
        if (value && !secrets.has(value)) {
          secretChars += value.length;
          if (value.length > 1024 || secretChars > 16 * 1024) {
            redactionLimited = true;
            return false;
          }
          secrets.add(value);
        }
      }
      const style = getComputedStyle(element);
      const rect = element.getBoundingClientRect();
      const hidden = style.display === "none" || style.contentVisibility === "hidden";
      const visible = !hidden && rect.width > 0 && rect.height > 0 && style.visibility === "visible" &&
        element.checkVisibility(visibilityOptions);
      if ((visible || style.display === "contents") &&
          (element.matches(embedded) || element.shadowRoot || element.localName.includes("-") || style.transform !== "none")) {
        reasons.add("unsupported");
      }
      const entry = { element, parent, style, rect, visible, hidden, record: null };
      visit.set(element, entry);
      if (hidden) {
        // Outside ordinary rendered evidence, but a hidden component or a
        // content-visibility boundary can conceal required layout evidence.
        if (style.contentVisibility === "hidden" || element.matches("[data-design-component],[data-design-variant]")) {
          reasons.add("missingRequired");
        }
        return true;
      }
      if (element.matches(embedded)) return true;
      if (visible || style.display === "contents") countAriaSource(element);
      for (let child = element.firstElementChild; child; child = child.nextElementSibling) {
        if (!walk(child, depth + 1, entry)) return false;
      }
      return true;
    }
    walk(root, 0, null);
    if (redactionLimited) {
      stability.stop();
      return { data: { redactionLimited: true } };
    }

    const markCut = () => reasons.add("missingRequired");
    const limit = (value, max = 1024) => {
      const text = String(value ?? "");
      if (text.length <= max) return text;
      markCut();
      return "";
    };
    const secretList = [...new Set([...secrets, ...options.secretValues])].sort((a, b) => b.length - a.length);
    const redact = (value) => {
      let text = value;
      for (const secret of secretList) {
        if (secret.length >= 4) text = text.replaceAll(secret, "[redacted]");
        else if (secret && text === secret) text = "[redacted]";
      }
      return text;
    };
    const clip = (value, max) => {
      const redacted = redact(value);
      if (redacted.length > max) markCut();
      return redacted.slice(0, max).replace(/[\ud800-\udbff]$/, "");
    };
    const identifier = (element, name) => {
      const value = element.getAttribute(name);
      if (!value) return null;
      if (value.length <= 64 && /^[a-zA-Z0-9_.:-]+$/.test(value) && redact(value) === value) return value;
      markCut();
      return null;
    };

    let textWork = 0;
    const textCache = new Map();
    function textOf(element) {
      if (textCache.has(element)) return textCache.get(element);
      if (!visit.has(element) || element.closest("[aria-hidden='true'], [inert]")) return "";
      let text = "";
      let separated = false;
      const consume = (node) => {
        for (let child = node.firstChild; child; child = child.nextSibling) {
          // Text and comments are independently bounded. Element eligibility
          // comes from the bounded walk, including exclusion of whole subtrees.
          if (++textWork > limits.visited * 8) {
            markCut();
            return false;
          }
          if (child.nodeType === 3) {
            const space = separated && text && !/\s$/.test(text) && !/^\s/.test(child.data) ? " " : "";
            const remaining = 1024 - text.length - space.length;
            text += space + child.data.slice(0, Math.max(0, remaining));
            separated = false;
            if (child.data.length > remaining) {
              markCut();
              return false;
            }
          } else if (child.nodeType === 1) {
            const entry = visit.get(child);
            if (!entry || entry.hidden || child.matches(field + "," + embedded + ",[aria-hidden='true'],[inert]")) continue;
            if (child.localName === "br") {
              // A rendered line break can have zero width.
              separated ||= child.checkVisibility(visibilityOptions);
              continue;
            }
            if (!entry.visible && entry.style.display !== "contents") continue;
            const block = entry.style.display !== "contents" && !entry.style.display.startsWith("inline");
            separated ||= block;
            if (!consume(child)) return false;
            separated ||= block;
          }
        }
        return true;
      };
      const complete = element.matches(field + "," + embedded) || consume(element);
      const normalized = complete ? text.replace(/\s+/g, " ").trim() : "";
      textCache.set(element, normalized);
      return normalized;
    }

    let visibleNodeCount = 0;
    const encoder = new TextEncoder();
    const encoded = (value) => encoder.encode(JSON.stringify(value)).length;
    // Space for the projection envelope and all coverage reasons, including
    // those learned after screenshot and ARIA collection.
    let bytes = 512;
    let full = false;
    for (const entry of visit.values()) {
      const { element, parent, style, rect, visible } = entry;
      entry.layoutOwner = parent?.record?.layout ? parent.record : parent?.layoutOwner ?? null;
      entry.componentOwner = parent?.declared && parent.record ? parent.record : parent?.componentOwner ?? null;
      const component = identifier(element, "data-design-component");
      const variant = identifier(element, "data-design-variant");
      entry.declared = component !== null || variant !== null;
      if (entry.declared && !visible && style.display !== "contents") markCut();
      const canonicalId = identifier(element, "data-canonical-id");
      const testId = identifier(element, "data-testid");
      const domId = identifier(element, "id");
      const descriptor = visible && element.matches(options.selector) ? describe(element, false, {
        textOf, limit, markCut, clip, stableId: canonicalId ?? testId ?? domId,
      }) : null;
      if (descriptor) visibleNodeCount++;
      if (!visible && !entry.declared) continue;
      if (records.length === limits.records) reasons.add("recordLimit");
      if (full || records.length === limits.records) continue;

      const parentRecord = visible ? entry.layoutOwner : null;
      const layout = visible ? measure(element, style, rect, parentRecord?.layout ?? null, inView) : null;
      if (layout && ((layout.rowGap === null && style.rowGap !== "normal") ||
                     (layout.columnGap === null && style.columnGap !== "normal"))) markCut();
      const publicRef = descriptor && descriptors.length < options.limit
        ? options.snapshotId + ":n" + (descriptors.length + 1) : null;
      let semantic = null;
      if (descriptor) {
        descriptor.role = limit(redact(descriptor.role), 64);
        descriptor.tag = limit(redact(descriptor.tag), 64);
        for (const key of Object.keys(descriptor.styles)) {
          descriptor.styles[key] = limit(redact(descriptor.styles[key]), 256);
        }
        const { role, name, text, tag, styles, clipped } = descriptor;
        semantic = { role, name, text, tag, clipped: clipped || layout.clipped, styles, publicRef };
      }
      const record = {
        id: records.length + 1, parentId: parentRecord?.id ?? null, children: [],
        componentParentId: entry.componentOwner?.id ?? null, canonicalId, testId, domId,
        component, variant, semantic, layout,
      };
      const size = encoded(record) + encoded(record.id) + 2;
      if (bytes + size > limits.bytes) {
        reasons.add("byteLimit");
        full = true;
        continue;
      }
      bytes += size;
      entry.record = record;
      records.push(record);
      parentRecord?.children.push(record.id);
      if (layout) samples.push({
        element, layout, parent: parentRecord?.layout ?? null,
        scrollLeft: element.scrollLeft, scrollTop: element.scrollTop,
      });
      if (publicRef) {
        elements.push(element);
        descriptors.push(descriptor);
      }
    }
    if (!records.some(({ layout }) => layout !== null)) reasons.add("missingRequired");
    return {
      data: {
        rootCount: 1, rootBounds: { x: rootRect.x, y: rootRect.y },
        descriptors, visibleNodeCount, records, visited, reasons: [...reasons],
        scopedSecrets: options.exclude ? [] : [...secrets], ariaLimited,
      },
      elements, finish: () => stability.finish(measure, viewportVisibility(clipParent)), stop: stability.stop,
    };
  } catch (error) {
    stability.stop();
    throw error;
  }
}

export function parityCollector(describe, viewportVisibility) {
  return new Function("options", `
    return (${collectParity.toString()})(options, ${describe.toString()}, ${viewportVisibility.toString()},
      ${layoutMeasurement.toString()}, ${watchParityCapture.toString()});
  `);
}
