// SPDX-License-Identifier: MPL-2.0

// Give styles and fonts two frames to settle. A throttled page can still
// return unverified evidence if it has enough time left for a capture.
export function settleParityPage(timeoutMs) {
  return new Promise((resolve) => {
    let frame;
    const done = (settled) => {
      clearTimeout(timer);
      cancelAnimationFrame(frame);
      resolve(settled);
    };
    const timer = setTimeout(() => done(false), timeoutMs);
    frame = requestAnimationFrame(() => {
      frame = requestAnimationFrame(() => done(true));
    });
  });
}

// All node references here belong to a single temporary evaluation handle.
// Only layout samples survive collection, for the post-capture check.
export function watchParityCapture(root, selector, excluded, samples, timeoutMs) {
  let changed = false;
  const clip = { x: scrollX, y: scrollY, width: innerWidth, height: innerHeight };
  const fontPending = document.fonts.status !== "loaded";
  const visibleMutation = (record) => {
    const node = record.target.nodeType === 1 ? record.target : record.target.parentElement;
    // Mutations of an excluded subtree's root can make it enter the scope.
    for (let current = record.type === "attributes" ? node?.parentElement : node;
         current && current !== root; current = current.parentElement) {
      if (excluded(current)) return false;
    }
    return true;
  };
  const observer = new MutationObserver((records) => { changed ||= records.some(visibleMutation); });
  observer.observe(document, { subtree: true, childList: true, attributes: true, characterData: true });
  const stop = () => {
    clearTimeout(timer);
    observer.disconnect();
  };
  const timer = setTimeout(() => {
    changed ||= observer.takeRecords().some(visibleMutation);
    stop();
  }, timeoutMs);
  return {
    stop,
    finish(measure, inView) {
      const reasons = [];
      changed ||= observer.takeRecords().some(visibleMutation);
      stop();
      if (fontPending || document.fonts.status !== "loaded") reasons.push("fontPending");
      const roots = document.querySelectorAll(selector);
      if (changed || roots.length !== 1 || roots[0] !== root || excluded(root)) reasons.push("mutation");
      if (clip.x !== scrollX || clip.y !== scrollY || clip.width !== innerWidth || clip.height !== innerHeight ||
          samples.some(({ element, layout, parent, scrollLeft, scrollTop }) =>
            !element.isConnected || element.scrollLeft !== scrollLeft || element.scrollTop !== scrollTop ||
            JSON.stringify(layout) !== JSON.stringify(measure(element, getComputedStyle(element),
              element.getBoundingClientRect(), parent, inView)))) {
        reasons.push("geometryChanged");
      }
      return reasons;
    },
  };
}
