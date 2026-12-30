import { agentActivity } from "./agent-activity.mjs";

export const CURSOR_WORLD = "FaifoCode agent cursor";

const PROVIDERS = new Map([
  ["antigravity", "Antigravity"], ["claude", "Claude"], ["codex", "Codex"],
  ["copilot", "Copilot"], ["cursor", "Cursor"], ["grok", "Grok Build"], ["grok-build", "Grok Build"],
]);
const LABELS = {
  click: "Click", type: "Type", press: "Press a key", hover: "Hover",
  select: "Select", scroll: "Scroll", navigate: "Open",
};

// Injected only into the main frame's isolated world. The popover is shown again on
// each move so it sits above a modal dialog. Its contents never enter the page's DOM
// tree or the accessibility tree, and the host never takes input.
function installAgentCursor() {
  if (window !== window.top || globalThis.faifocodeAgentCursor) return;
  const host = document.createElement("div");
  host.popover = "manual";
  host.inert = true;
  host.setAttribute("aria-hidden", "true");
  const root = host.attachShadow({ mode: "closed" });
  const style = new CSSStyleSheet();
  style.replaceSync(`
    :host { all: initial !important; position: fixed !important;
      inset: var(--faifocode-cursor-y, 0px) auto auto var(--faifocode-cursor-x, 0px) !important;
      width: 0 !important; height: 0 !important; overflow: visible !important; pointer-events: none !important; }
    :host::backdrop { background: transparent !important; pointer-events: none !important; }
    svg, span { position: absolute; pointer-events: none; user-select: none; }
    svg { left: -2px; top: -2px; }
    span { box-sizing: border-box; padding: 3px 8px; border: 1px solid white;
      background: #365fd6; color: white; border-radius: 999px; white-space: nowrap;
      font: 500 12px/16px system-ui, sans-serif; }
    .ring { top: -18px; left: -18px; width: 36px; height: 36px; padding: 0; opacity: 0;
      border: 2px solid #365fd6; background: transparent; }
  `);
  root.adoptedStyleSheets = [style];
  const ring = document.createElement("span");
  ring.className = "ring";
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("width", "28");
  svg.setAttribute("height", "28");
  svg.setAttribute("viewBox", "-2 -2 24 24");
  const dart = document.createElementNS(svg.namespaceURI, "path");
  dart.setAttribute("d", "M 0 0 L 7.2 20 L 10.8 10.8 L 20 7.2 Z");
  dart.setAttribute("fill", "#365fd6");
  dart.setAttribute("stroke", "white");
  dart.setAttribute("stroke-width", "2");
  dart.setAttribute("stroke-linejoin", "round");
  svg.append(dart);
  const label = document.createElement("span");
  root.append(ring, svg, label);
  let pulse;

  globalThis.faifocodeAgentCursor = {
    draw({ x, y, labelText, clicked }) {
      if (host.matches(":popover-open")) host.hidePopover();
      if (!host.isConnected) document.documentElement.append(host);
      host.style.setProperty("--faifocode-cursor-x", `${x}px`, "important");
      host.style.setProperty("--faifocode-cursor-y", `${y}px`, "important");
      label.textContent = labelText;
      host.showPopover();
      const labelX = x + 18 + label.offsetWidth < innerWidth ? 18 : Math.max(-x, -label.offsetWidth - 6);
      label.style.left = `${labelX}px`;
      label.style.top = y + 24 < innerHeight ? "10px" : "-24px";
      pulse?.cancel();
      if (clicked) {
        const reduced = matchMedia("(prefers-reduced-motion: reduce)").matches;
        const scale = reduced ? 1 : 0.35;
        pulse = ring.animate([{ opacity: 0.9, transform: `scale(${scale})` }, { opacity: 0, transform: "scale(1)" }], {
          duration: 420, easing: "ease-out",
        });
      }
    },
    remove() {
      host.remove();
    },
  };
}

const INSTALL = `(${installAgentCursor.toString()})();`;

export class AgentCursor {
  constructor({ page, provider, allows }) {
    this.page = page;
    this.provider = PROVIDERS.get(String(provider ?? "").toLowerCase()) ?? "Agent";
    this.allows = allows;
    this.client = null;
    this.queue = Promise.resolve();
    this.position = null;
    this.sequence = -1;
    page.on("framenavigated", (frame) => {
      if (frame === page.mainFrame() && this.position) this.enqueue(() => this.draw(false)).catch(() => {});
    });
  }

  enqueue(operation) {
    const run = this.queue.then(operation);
    this.queue = run.catch(() => {});
    return run;
  }

  async invoke(method, input = undefined) {
    if (!this.client) {
      const cdp = await this.page.context().newCDPSession(this.page);
      try {
        await cdp.send("Page.enable");
        await cdp.send("Page.addScriptToEvaluateOnNewDocument", {
          source: INSTALL, worldName: CURSOR_WORLD, runImmediately: true,
        });
      } catch (error) {
        await cdp.detach().catch(() => {});
        throw error;
      }
      this.client = cdp;
    }
    const { frameTree } = await this.client.send("Page.getFrameTree");
    const { executionContextId } = await this.client.send("Page.createIsolatedWorld", {
      frameId: frameTree.frame.id, worldName: CURSOR_WORLD,
    });
    const call = `globalThis.faifocodeAgentCursor?.${method}(${input === undefined ? "" : JSON.stringify(input)})`;
    const { exceptionDetails } = await this.client.send("Runtime.evaluate", {
      contextId: executionContextId,
      // On a navigation that creates the world before the registered script runs, install
      // its idempotent bootstrap before drawing. A remove never creates an overlay.
      expression: method === "draw" ? `${INSTALL}\n${call}` : call,
      returnByValue: true,
    });
    if (exceptionDetails) throw new Error("Could not update the agent cursor");
  }

  draw(clicked) {
    if (!this.position || !this.allows()) return;
    return this.invoke("draw", { ...this.position, clicked });
  }

  move(sequence, type, point) {
    this.enqueue(() => {
      if (sequence < this.sequence) return;
      this.sequence = sequence;
      if (!point && !this.position) return;
      const action = agentActivity(type, true);
      this.position = { ...(point ?? this.position), labelText: `${this.provider} · ${LABELS[action]}` };
      return this.draw(action === "click" && Boolean(point));
    }).catch(() => {});
  }

  withoutCursor(operation) {
    return this.enqueue(async () => {
      const drawn = Boolean(this.client);
      if (drawn) await this.invoke("remove");
      try {
        return await operation();
      } finally {
        if (drawn) await this.draw(false)?.catch(() => {});
      }
    });
  }
}
