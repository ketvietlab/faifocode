const AGENT_ACTIONS = {
  click: "click",
  check: "click",
  fill: "type",
  press: "press",
  hover: "hover",
  select: "select",
  scroll: "scroll",
  navigate: "navigate",
  history: "navigate",
  reload: "navigate",
};

export function agentActivity(type, windowed) {
  return type === "type" && windowed ? "type" : AGENT_ACTIONS[type];
}

// Call before an action, then call the result after it succeeds. A control that had to
// scroll into view uses its second position. The action waits for neither measurement.
export function trackActivity(type, handle, viewport, report) {
  const box = () => handle?.boundingBox().catch(() => null) ?? Promise.resolve(null);
  const before = box();
  return () => {
    const after = box();
    Promise.all([before, after]).then(([first, second]) => {
      const center = (bounds) =>
        bounds && { x: Math.round(bounds.x + bounds.width / 2), y: Math.round(bounds.y + bounds.height / 2) };
      const inView = (point) =>
        point && point.x >= 0 && point.y >= 0 && point.x < viewport.width && point.y < viewport.height;
      let point = center(first);
      if (!inView(point)) point = center(second);
      if (!handle && type === "scroll") point = { x: viewport.width / 2, y: viewport.height / 2 };
      report(inView(point) ? point : null);
    });
  };
}
