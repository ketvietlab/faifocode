// SPDX-License-Identifier: MPL-2.0

// Serialized into the browser evaluation along with the observation descriptor.
export function layoutMeasurement(element, style, rect, parent, inView) {
  const pixel = (value) => /^\d+(?:\.\d+)?px$/.test(value) ? Number.parseFloat(value) : null;
  const edge = (name, suffix = "") => ({
    top: pixel(style[name + "Top" + suffix]) ?? 0,
    right: pixel(style[name + "Right" + suffix]) ?? 0,
    bottom: pixel(style[name + "Bottom" + suffix]) ?? 0,
    left: pixel(style[name + "Left" + suffix]) ?? 0,
  });
  const { x, y, width, height } = rect;
  const box = { x, y, width, height };
  const padding = edge("padding");
  const border = edge("border", "Width");
  const offset = parent && {
    x: x - parent.box.x - parent.border.left - parent.padding.left,
    y: y - parent.box.y - parent.border.top - parent.padding.top,
  };
  const { scrollWidth, scrollHeight } = element;
  const { display, direction, writingMode, justifyContent, alignItems, overflowX, overflowY } = style;
  return { box, offset, padding, border, display, direction, writingMode,
    rowGap: pixel(style.rowGap), columnGap: pixel(style.columnGap),
    justifyContent, alignItems, overflowX, overflowY, scrollWidth, scrollHeight,
    clipped: x < 0 || y < 0 || rect.right > innerWidth || rect.bottom > innerHeight ||
      !inView(element, box, true) || (overflowX !== "visible" && scrollWidth > element.clientWidth) ||
      (overflowY !== "visible" && scrollHeight > element.clientHeight) };
}
