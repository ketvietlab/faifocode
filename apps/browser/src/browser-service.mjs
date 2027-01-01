import fs from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { createHash, randomUUID } from "node:crypto";
import { createRequire } from "node:module";
import { trackActivity } from "./agent-activity.mjs";
import { AgentCursor } from "./agent-cursor.mjs";
import { launchSelectedBrowser } from "./browser-engine-launch.mjs";
import { BrowserTab } from "./browser-tab.mjs";
import { loadPart } from "./load-part.mjs";
import { readNativeCapture } from "./native-capture.mjs";
import { BrowserApiError, assertApi, toApiError } from "./errors.mjs";
import { defaultBrowserCacheDir, enginePreference } from "./engine.mjs";
import { OriginPolicy, safeUrl } from "./origin-policy.mjs";
import {
  BASIC_AUTH_TEXT_HEADROOM, basicAddressChecks, basicRedactor, fenceBasicChallenges, keepBasicInChromium, requireSafeBasicTracing, scrubBasicReply,
} from "./http-basic-auth.mjs";
import { addDevelopmentOrigins } from "./redaction.mjs";
import { isNamedTarget, resolveTarget, targetSummary } from "./targets.mjs";
import { LoginStore, fillSecret, filterState, withoutSecrets } from "./login-store.mjs";
import { assertValidSelector, disposeHandles, readLegacyDescriptor } from "./observation.mjs";
import { inspectSemanticNode, observeBrowserPage } from "./browser-observation.mjs";
import { PageDiagnostics } from "./page-diagnostics.mjs";
import { prepareSemanticContext, SemanticView } from "./semantic-view.mjs";
import { inspectCompact } from "./compact-inspect.mjs";
import { CHECK_CONDITIONS, waitForCheck } from "./wait-checks.mjs";
import { inspectHandle, inspectLocator, inspectionOptions } from "./inspection.mjs";
import { compareRaster, compareSnapshots } from "./comparator.mjs";
import { comparisonReport } from "./comparison-report.mjs";
import { ParityEvidenceStore } from "./parity-evidence.mjs";
import { ParityReports } from "./parity-service.mjs";
import { TurnGate, releaseKeys } from "./turn-gate.mjs";
import { INSPECT_QUERIES, LIMITS, METHODS, PROTOCOL_VERSION, VIEW_MODES, parseParams, protocolSchema } from "./protocol.mjs";

const require = createRequire(import.meta.url);
const { version: playwrightVersion } = require("playwright-core/package.json");

const digest = (bytes) => createHash("sha256").update(bytes).digest("hex");
const sanitizeLabel = (label) => String(label || "capture").replace(/[^a-zA-Z0-9_-]+/g, "-").slice(0, 60);
const clip = (value, maxLength) => String(value ?? "").slice(0, maxLength);
const pngSize = (bytes) => ({ width: bytes.readUInt32BE(16), height: bytes.readUInt32BE(20) });
const CLOSED_WINDOW_NOTICE_MS = 100;
const WINDOW_SCREENSHOT_MS = 5_000;

function rememberClosed(entries, id, reason, limit) {
  entries.set(id, reason);
  if (entries.size > limit) entries.delete(entries.keys().next().value);
}

function closedWindowError(reason) {
  return reason === "browser_exited"
    ? new BrowserApiError("BROWSER_DISCONNECTED", "Chrome exited during this browser session")
    : new BrowserApiError("PAGE_CLOSED", "The Chrome window or tab was closed");
}

function minimizedCaptureError() {
  return new BrowserApiError("WINDOW_MINIMIZED", "Chrome is minimized. Restore its window to capture the page.");
}

// Allowed while the turn is stopped: closing what is open, and what only describes this server.
const WHILE_STOPPED = new Set([
  "browser.capabilities",
  "browser.protocol.schema",
  "browser.page.close",
  "browser.session.close",
  "browser.login.forget",
]);

const FORBIDDEN_REQUEST_HEADERS = new Set([
  "connection",
  "content-length",
  "cookie",
  "cookie2",
  "expect",
  "host",
  "keep-alive",
  "te",
  "trailer",
  "transfer-encoding",
  "upgrade",
]);

async function withTimeout(promise, timeoutMs, message) {
  let timer;
  try {
    return await Promise.race([
      promise,
      new Promise((_, reject) => {
        timer = setTimeout(() => reject(new BrowserApiError("TIMEOUT", message)), timeoutMs);
      }),
    ]);
  } finally {
    clearTimeout(timer);
  }
}

export class BrowserService {
  constructor({
    artifactsDir = path.join(os.tmpdir(), `faifocode-browser-${process.pid}`),
    allowedOrigins = ["loopback"],
    exposeArtifactPaths = true,
    retainArtifacts = false,
    nativeCaptureRoot = path.join(os.tmpdir(), `faifocode-browser-native-${process.getuid?.() ?? "user"}`),
    // { preference, cacheDir, allowDownload, probes }; defaults come from
    // FAIFOCODE_BROWSER_ENGINE, FAIFOCODE_BROWSER_CACHE and FAIFOCODE_BROWSER_DOWNLOAD.
    engine = {},
    windowRequested = process.env.FAIFOCODE_BROWSER_WINDOW === "1",
    provider = process.env.FAIFOCODE_BROWSER_PROVIDER,
    // How long the browser stays open for another session after the last one closed.
    idleCloseMs = 15_000,
    // { socketPath, token, timing } of the daemon's browser tab channel, if the host gave one.
    tab = null,
    // Where saved logins and the user's secrets.json live (FAIFOCODE_BROWSER_STATE_DIR).
    stateDir = undefined,
  } = {}) {
    this.artifactsDir = path.resolve(artifactsDir);
    this.nativeCaptureRoot = path.resolve(nativeCaptureRoot);
    this.engineOptions = {
      preference: engine.preference ?? process.env.FAIFOCODE_BROWSER_ENGINE,
      cacheDir: engine.cacheDir ?? (process.env.FAIFOCODE_BROWSER_CACHE || defaultBrowserCacheDir()),
      allowDownload: engine.allowDownload ?? process.env.FAIFOCODE_BROWSER_DOWNLOAD !== "0",
      probes: engine.probes,
    };
    this.engine = null;
    this.windowRequested = windowRequested;
    this.provider = provider;
    this.windowMode = null;
    // The host ceiling. Sessions can only narrow it.
    this.hostPolicy = new OriginPolicy(allowedOrigins);
    addDevelopmentOrigins(this.hostPolicy.entries);
    this.logins = new LoginStore(stateDir);
    // Secrets filled so far, kept out of every reply.
    this.filledSecrets = new Set();
    this.exposeArtifactPaths = exposeArtifactPaths;
    this.retainArtifacts = retainArtifacts;
    this.browser = null;
    this.browserPromise = null;
    this.sessions = new Map();
    // Keep charging pages during session teardown, until Chromium closes them.
    this.openPages = new Map();
    this.openingPages = 0;
    this.closedWindowSessions = new Map();
    this.windowCleanup = new Set();
    // Sessions still starting count against LIMITS.maxSessions too.
    this.startingSessions = 0;
    this.idleCloseMs = idleCloseMs;
    this.idleTimer = null;
    // Browsers that have not ended yet, each as a promise of its end.
    this.runningBrowsers = new Set();
    this.parityEvidence = new ParityEvidenceStore();
    this.parityReports = new ParityReports();
    this.turn = new TurnGate(() => {
      this.parityEvidence.clear();
      for (const record of this.openPages.keys()) {
        record.semantic.clear();
        if (record.semanticSnapshot) this.invalidate(record);
      }
    });
    this.tab = tab && new BrowserTab({
      ...tab,
      turn: this.turn,
      isAllowed: (session, url) => this.isAddressAllowed(session, url),
    });
    this.snapshots = new Map();
    this.captures = new Map();
    this.diffs = new Map();
    this.sequence = 0;
    this.openedPageCount = 0;
  }

  capabilities() {
    return {
      protocolVersion: PROTOCOL_VERSION,
      designParity: { version: 1 },
      httpBasicAuth: true,
      ...(this.windowMode && { window: this.windowMode }),
      engine: {
        adapter: "playwright",
        browser: "chromium",
        playwrightVersion,
        // "auto" | "chrome" | "msedge" | "bundled" | "playwright" as requested by the host.
        preference: this.safePreference(),
        // Resolved at the first session: chrome/msedge (system install), bundled
        // (FaifoCode-managed Chrome for Testing) or playwright (development cache).
        name: this.engine?.name ?? null,
        source: this.engine?.source ?? null,
        browserVersion: this.browser?.version() ?? null,
        isolatedProfile: true,
      },
      methods: METHODS,
      actions: ["click", "fill", "type", "press", "hover", "check", "select", "scroll", "navigate", "history", "reload"],
      targets: ["nodeRef", "role", "cell"],
      waits: ["load", "text", "url", "settled", ...CHECK_CONDITIONS],
      limits: LIMITS,
      hostPolicy: { allowedOrigins: this.hostPolicy.entries },
      observation: {
        semanticNodes: true,
        ariaSnapshot: true,
        geometry: true,
        computedStyles: true,
        screenshot: true,
        subframes: false,
        visibleOnly: true,
        views: VIEW_MODES,
      },
      // Read-only page diagnostics; none of them runs caller-supplied script.
      diagnostics: {
        consoleMessages: true,
        pageErrors: true,
        unhandledRejections: true,
        network: true,
        networkBodies: false,
        inspect: true,
        inspectQueries: INSPECT_QUERIES,
        inspectCompact: true,
        navigationKind: true,
      },
      limitations: [
        "Chromium-family engines only (system Chrome or Edge, or FaifoCode-managed Chrome for Testing)",
        "Node references are valid only for the latest snapshot of a page and are re-verified by tag, role and name before acting",
        "Subframe content is not included in semantic nodes",
        "Profiles, downloads and service workers are not kept; only a login saved by name outlives its session",
        "Session requests do not follow redirects or expose response bodies and headers",
        "Page network entries carry method, URL, status, encoded body size and timing, never headers or bodies",
        "Diagnostics cover the main frame's console and errors; worker and subframe consoles are not included",
        "Arbitrary JavaScript execution is not exposed",
      ],
    };
  }

  safePreference() {
    try {
      return enginePreference({ FAIFOCODE_BROWSER_ENGINE: this.engineOptions.preference });
    } catch {
      return "invalid";
    }
  }

  launchEngine() {
    return launchSelectedBrowser(this.engineOptions, this.windowRequested);
  }

  async ensureBrowser() {
    if (!this.browserPromise) {
      this.browserPromise = this.launchEngine().then(
        (launch) => {
          const { browser, engine, finished, mode } = launch;
          this.runningBrowsers.add(finished);
          finished.finally(() => this.runningBrowsers.delete(finished));
          if (!browser.isConnected()) {
            this.browserPromise = null;
            throw new BrowserApiError("BROWSER_DISCONNECTED", "The browser exited during launch");
          }
          this.engine = engine;
          if (mode) {
            this.windowMode = mode;
            this.tab?.setWindowMode(mode);
          }
          this.browser = browser;
          browser.on("disconnected", () => {
            if (this.browser === browser) {
              this.browser = null;
              this.browserPromise = null;
            }
            for (const session of this.sessions.values()) {
              if (session.browser !== browser) continue;
              session.disconnected = true;
              if (session.window) this.endWindowSession(session, "browser_exited");
            }
          });
          return launch;
        },
        (error) => {
          this.browserPromise = null;
          throw toApiError(error, "BROWSER_LAUNCH_FAILED");
        },
      );
    }
    return this.browserPromise;
  }

  // Without a session the browser is closed after a short while; the next session starts another.
  closeWhenIdle() {
    clearTimeout(this.idleTimer);
    this.idleTimer = null;
    if (this.sessions.size + this.startingSessions > 0 || !this.browser) return;
    this.idleTimer = setTimeout(() => {
      this.idleTimer = null;
      const browser = this.browser;
      this.browser = null;
      this.browserPromise = null;
      browser?.close().catch(() => {});
    }, this.idleCloseMs);
    this.idleTimer.unref();
  }

  async createSession(options = {}) {
    assertApi(
      this.sessions.size + this.startingSessions < LIMITS.maxSessions,
      "LIMIT_REACHED",
      `At most ${LIMITS.maxSessions} browser sessions can be open; close one first`,
      { limit: LIMITS.maxSessions },
    );
    this.startingSessions += 1;
    this.tab?.start();
    clearTimeout(this.idleTimer);
    try {
      const created = await this.startSession(options);
      // A session whose call was already answered with TURN_STOPPED has no one to close it.
      if (this.turn.stopped) await this.closeSession(created).catch(() => {});
      this.turn.check();
      return created;
    } finally {
      this.startingSessions -= 1;
      this.closeWhenIdle();
    }
  }

  async startSession({
    viewport = { width: 1440, height: 900 },
    deviceScaleFactor = 1,
    theme = "light",
    locale = "en-US",
    reducedMotion = "reduce",
    allowedOrigins,
    evidenceContext = {},
    login,
    httpBasicAuth,
  } = {}) {
    const policy = this.hostPolicy.narrow(allowedOrigins);
    const credentials = httpBasicAuth === undefined ? null : await this.logins.httpBasic(httpBasicAuth.secret, policy);
    if (credentials) requireSafeBasicTracing();
    const storageState = login === undefined ? undefined : filterState(await this.logins.load(login), policy);
    // Without its proxy a session could reach any origin, so none starts before it is loaded.
    const { startOriginProxy } = await loadPart("the origin proxy", () => import("./origin-proxy.mjs"));
    const { browser, window, mode, engine } = await this.ensureBrowser();
    if (credentials) fenceBasicChallenges(browser);
    const basicAddresses = basicAddressChecks(credentials);
    const sessionId = `session-${randomUUID()}`;
    const session = {
      sessionId,
      createdAt: Date.now(),
      browser,
      window,
      policy,
      filledSecrets: this.filledSecrets,
      context: null,
      redactBasic: credentials ? basicRedactor(credentials) : undefined,
      redactBasicReply: credentials ? basicRedactor(credentials, { short: false }) : undefined,
      proxy: null,
      pages: new Map(),
      closedPages: window ? new Map() : null,
      openingPages: 0,
      unclaimedPages: new Set(),
      // Calls of openPage under way, whose pages are reported once they have loaded.
      opening: 0,
      pageByHandle: new WeakMap(),
      blockedRequests: [],
      blockedRequestCount: 0,
      // Origins the proxy could not reach, the latest failure of each, in order of failing.
      unreachable: new Map(),
      unreachableCount: 0,
      evidenceContext: structuredClone(evidenceContext),
      environment: {
        viewport: { width: viewport.width, height: viewport.height },
        deviceScaleFactor,
        theme,
        locale,
        reducedMotion,
        browserEngine: engine.name,
        browserVersion: browser.version(),
      },
      disconnected: false,
    };
    session.proxy = await startOriginProxy({
      allowsUrl: (url) => policy.allows(url),
      allowsAuthority: (authority) => policy.allowsAuthority(authority),
      allowsAddress: (url, address) => policy.allowsAddress(url, address) && (basicAddresses.url?.(url, address) ?? true),
      allowsAuthorityAddress: (authority, address) =>
        policy.allowsAuthorityAddress(authority, address) && (basicAddresses.authority?.(authority, address) ?? true),
      onBlocked: (url) => {
        session.blockedRequestCount += 1;
        if (session.blockedRequests.length < 50) session.blockedRequests.push(safeUrl(url));
      },
      onUnreachable: (url, cause) => {
        session.unreachableCount += 1;
        session.unreachable.set(new URL(url).origin, { cause, at: session.unreachableCount });
      },
    });
    try {
      const options = {
        viewport: session.environment.viewport,
        deviceScaleFactor,
        colorScheme: theme,
        locale,
        reducedMotion,
        // Loopback is proxied too, so the policy also covers local services.
        proxy: { server: session.proxy.server, bypass: "<-loopback>" },
        acceptDownloads: false,
        serviceWorkers: "block",
        ...(credentials && { httpCredentials: { ...credentials, send: "unauthorized" } }),
        ...(storageState ? { storageState } : {}),
      };
      session.context = await browser.newContext(options);
      if (credentials) keepBasicInChromium(session.context);
      session.semanticFactory = await prepareSemanticContext(session.context);
    } catch (error) {
      await Promise.all([session.context?.close().catch(() => {}), session.proxy.close()]);
      if (error instanceof BrowserApiError && error.code === "BASIC_AUTH_UNAVAILABLE") throw error;
      if (credentials) throw new BrowserApiError("SESSION_CREATE_FAILED", "Could not start the HTTP Basic Auth session");
      throw toApiError(error, "SESSION_CREATE_FAILED");
    }
    session.context.on("page", (page) => this.pageAppeared(session, page));
    this.sessions.set(sessionId, session);
    return {
      sessionId,
      ...(mode && { window: mode }),
      environment: structuredClone(session.environment),
      allowedOrigins: policy.entries,
      ...(login === undefined ? {} : { login }),
    };
  }

  async saveLogin({ sessionId, name }) {
    const session = this.getSession(sessionId);
    const state = filterState(await session.context.storageState({ indexedDB: true }), session.policy);
    if (session.redactBasic) {
      const json = JSON.stringify(state);
      const safe = JSON.stringify(state, (_, value) => typeof value === "string" ? session.redactBasic(value) : value);
      assertApi(safe === json && session.redactBasicReply(json) === json, "LOGIN_UNSAFE",
        "The session storage contains HTTP Basic Auth credentials and cannot be saved");
    }
    return { outcome: "saved", ...(await this.logins.save(name, state)) };
  }

  async listLogins() {
    return { logins: await this.logins.list(), secrets: await this.logins.secretNames() };
  }

  async forgetLogin({ name }) {
    await this.logins.forget(name);
    return { outcome: "forgotten", name };
  }

  getSession(sessionId) {
    const session = this.sessions.get(sessionId);
    const windowEnded = this.closedWindowSessions.get(sessionId);
    if (windowEnded) throw closedWindowError(windowEnded);
    assertApi(session, "SESSION_NOT_FOUND", `Unknown browser session: ${sessionId}`);
    assertApi(!session.disconnected, "BROWSER_DISCONNECTED", "The browser process for this session has exited");
    return session;
  }

  getPage(session, pageId) {
    const record = session.pages.get(pageId);
    if (session.closedPages?.has(pageId)) throw closedWindowError("closed");
    assertApi(record && !record.page.isClosed(), "PAGE_NOT_FOUND", `Unknown browser page: ${pageId}`);
    this.tab?.use(pageId);
    return record;
  }

  hasPageSlot() {
    return this.openPages.size + this.openingPages < LIMITS.maxPages;
  }

  pageLimitError() {
    const openPages = [];
    for (const [record, session] of this.openPages) {
      if (!record.loading && !record.closing && this.sessions.has(session.sessionId)) {
        openPages.push({ sessionId: session.sessionId, pageId: record.pageId });
      }
    }
    return new BrowserApiError(
      "LIMIT_REACHED",
      `At most ${LIMITS.maxPages} pages can be open across browser sessions. Use browser_act with action.type "navigate" on an existing page, or use browser_close_page to free a slot. If pages are still opening, wait for them to finish.`,
      { limit: LIMITS.maxPages, openPages },
    );
  }

  pageAppeared(session, page) {
    // Playwright also emits "page" for newPage(). Its result identifies which page
    // owns the reservation. Hold at most one unidentified handle per pending open.
    if (session.unclaimedPages.size < session.openingPages) {
      session.unclaimedPages.add(page);
      return;
    }
    this.admitPage(session, page);
  }

  admitPage(session, page) {
    if (page.isClosed()) return null;
    if (session.pageByHandle.has(page)) return session.pageByHandle.get(page);
    if (!this.sessions.has(session.sessionId) || !this.hasPageSlot()) {
      session.pageByHandle.set(page, null);
      page.close().catch(() => {});
      return null;
    }
    return this.adoptPage(session, page);
  }

  adoptPage(session, page) {
    const semantic = new SemanticView(page, session.semanticFactory, session.redactBasic);
    const record = {
      pageId: `page-${randomUUID()}`,
      // Where the page stands among all pages in the order they were opened.
      order: ++this.openedPageCount,
      page,
      documentRevision: 0,
      actionSequence: 0,
      lastSnapshotId: null,
      handles: new Map(),
      fingerprints: new Map(),
      queue: Promise.resolve(),
      openerPageId: null,
      dialogsDismissed: 0,
      semantic,
      // Listeners attach now, before the first navigation, so its console output is kept.
      diagnostics: new PageDiagnostics(page, () => {
        semantic.clear({ preserveScope: true });
        if (record.semanticSnapshot) this.invalidate(record);
      }, session.redactBasic),
    };
    session.pageByHandle.set(page, record);
    session.pages.set(record.pageId, record);
    this.openPages.set(record, session);
    if (session.window) {
      record.cursor = new AgentCursor({ page, provider: this.provider, allows: () => this.isPageAllowed(session, record) });
    }
    page.opener().then(
      (opener) => {
        record.openerPageId = opener ? session.pageByHandle.get(opener)?.pageId ?? null : null;
      },
      () => {},
    );
    page.on("framenavigated", (frame) => {
      if (frame !== page.mainFrame()) return;
      record.documentRevision += 1;
      this.invalidate(record);
      if (!record.diagnostics.cdp) semantic.clear({ preserveScope: true });
    });
    // An open dialog blocks every later operation on the page.
    page.on("dialog", (dialog) => {
      record.dialogsDismissed += 1;
      dialog.dismiss().catch(() => {});
    });
    // Playwright emits the opener's popup event after the context's page event.
    page.on("popup", (popup) => {
      if (session.unclaimedPages.delete(popup)) this.admitPage(session, popup);
    });
    page.on("crash", () => {
      this.parityEvidence.deleteWhere((entry) => entry.pageId === record.pageId);
      semantic.clear();
      this.invalidate(record);
      this.tab?.gone(record, "crashed");
    });
    if (this.tab) {
      // A popup; a page that openPage is loading waits for it.
      if (session.opening === 0) this.tab.add(session, record);
    }
    page.on("close", () => {
      this.parityEvidence.deleteWhere((entry) => entry.pageId === record.pageId);
      this.openPages.delete(record);
      this.tab?.gone(record, null, session.browser);
      this.invalidate(record);
      semantic.clear();
      record.diagnostics.close().catch(() => {});
      if (session.pages.get(record.pageId) === record) session.pages.delete(record.pageId);
      if (session.window && !record.closing && this.sessions.has(session.sessionId)) {
        record.closedExternally = true;
        rememberClosed(session.closedPages, record.pageId, "closed", LIMITS.maxPages);
        if (session.pages.size || session.openingPages) return;
        // Chromium sends page close before disconnect. Give it a chance to report an app exit.
        setTimeout(() => {
          if (this.sessions.has(session.sessionId) && !session.pages.size && !session.openingPages) {
            this.endWindowSession(session, session.browser.isConnected() ? "closed" : "browser_exited");
          }
        }, CLOSED_WINDOW_NOTICE_MS).unref();
      }
    });
    return record;
  }

  invalidate(record) {
    return disposeHandles(this.takeSnapshotHandles(record));
  }

  // Serializes state-changing operations per page so fencing checks and the
  // invalidation they guard cannot interleave.
  withPage(sessionId, pageId, operation, { whileStopped = false } = {}) {
    const session = this.getSession(sessionId);
    const record = this.getPage(session, pageId);
    const run = record.queue.then(() => {
      if (!whileStopped) this.turn.check();
      this.getPage(this.getSession(sessionId), pageId);
      if (whileStopped) return operation(session, record);
      // Giving up a navigation does not stop the browser's, which would hold the page.
      const { signal } = this.turn;
      const halt = () => record.diagnostics.stopLoading();
      signal.addEventListener("abort", halt, { once: true });
      return operation(session, record).catch((error) => {
        if (session.window && !session.browser.isConnected()) throw closedWindowError("browser_exited");
        if (record.closedExternally) throw closedWindowError("closed");
        throw error;
      }).finally(() => {
        signal.removeEventListener("abort", halt);
        this.tab?.changed(record);
      });
    });
    record.queue = run.then(() => {}, () => {});
    return run;
  }

  isPageAllowed(session, record) {
    return this.isAddressAllowed(session, record.page.url());
  }

  isAddressAllowed(session, url) {
    return url === "about:blank" || session.policy.allows(url);
  }

  assertPageAllowed(session, record) {
    if (!this.isPageAllowed(session, record)) {
      throw new BrowserApiError("NAVIGATION_DENIED", "The page is outside the session origin policy", {
        url: safeUrl(record.page.url()),
      });
    }
  }

  async request({ sessionId, url, method = "GET", headers = {}, json, timeoutMs = 15_000 }) {
    const session = this.getSession(sessionId);
    session.policy.require(url, "REQUEST_DENIED");
    for (const name of Object.keys(headers)) {
      const lower = name.toLowerCase();
      assertApi(
        !FORBIDDEN_REQUEST_HEADERS.has(lower) && !lower.startsWith("proxy-"),
        "INVALID_ARGUMENT",
        `Request header is not allowed: ${name}`,
      );
    }
    assertApi(
      json === undefined || !["GET", "DELETE"].includes(method),
      "INVALID_ARGUMENT",
      `${method} requests cannot include a JSON body`,
    );
    let response;
    try {
      response = await session.context.request.fetch(url, {
        method,
        headers,
        ...(json === undefined ? {} : { data: json }),
        timeout: timeoutMs,
        signal: this.turn.signal,
        maxRedirects: 0,
        failOnStatusCode: false,
      });
    } catch (error) {
      throw toApiError(error, "REQUEST_FAILED", session.redactBasic);
    }
    try {
      const status = response.status();
      const contentType = response.headers()["content-type"];
      return {
        outcome: response.ok() ? "accepted" : "rejected",
        sessionId,
        url: safeUrl(url),
        status,
        ok: response.ok(),
        redirected: status >= 300 && status < 400,
        contentType: contentType === undefined ? null : clip(session.redactBasic?.(contentType) ?? contentType, 200),
      };
    } finally {
      await response.dispose().catch(() => {});
    }
  }

  // The snapshot a caller asked for together with an operation. The operation has already
  // happened, so a failed observation is reported, never thrown.
  async observationAfter(sessionId, pageId, options = true) {
    const chosen = options === true ? {} : options;
    try {
      const snapshot = await this.observe({ sessionId, pageId, ...chosen });
      // It repeats the nodes; a caller that wants it asks with maxAriaChars.
      if (chosen.maxAriaChars === undefined) delete snapshot.ariaSnapshot;
      return snapshot;
    } catch (error) {
      const apiError = toApiError(error, "OBSERVATION_FAILED", this.sessions.get(sessionId)?.redactBasic);
      return { error: { code: apiError.code, message: apiError.message } };
    }
  }

  async open({ observe = false, ...input }) {
    const opened = await this.openPage(input);
    if (!observe) return opened;
    return { ...opened, observation: await this.observationAfter(input.sessionId, opened.pageId, observe) };
  }

  async openPage({ sessionId, url, waitUntil = "domcontentloaded", timeoutMs = 15_000 }) {
    const session = this.getSession(sessionId);
    session.policy.require(url);
    session.opening += 1;
    try {
      return await this.loadPage(session, { sessionId, url, waitUntil, timeoutMs });
    } finally {
      session.opening -= 1;
      // Popups that appeared while pages were loading.
      if (session.opening === 0) for (const record of session.pages.values()) this.tab?.add(session, record);
    }
  }

  // An HTTP 502 may resolve page.goto, whereas a failed HTTPS tunnel rejects it.
  // Only the proxy's connection record can explain whether a server answered.
  async navigate(session, page, url, options) {
    const before = session.unreachableCount;
    // The last address asked for, which a redirect may have moved.
    let target = url;
    const track = (request) => {
      if (request.isNavigationRequest() && request.frame() === page.mainFrame()) target = request.url();
    };
    page.on("request", track);
    const unreachableError = (navigationUrl) => {
      const address = new URL(navigationUrl).origin;
      const failure = session.unreachable.get(address);
      if (!failure || failure.at <= before) return null;
      return new BrowserApiError("NAVIGATION_FAILED", `No server answered at ${address} (${failure.cause})`, {
        url: safeUrl(navigationUrl),
        cause: failure.cause,
      });
    };
    let response;
    try {
      response = await page.goto(url, options);
    } catch (error) {
      throw unreachableError(target) ?? error;
    } finally {
      page.off("request", track);
    }
    if (response?.status() === 502) {
      const finalUrl = response.url();
      throw unreachableError(finalUrl) ??
        new BrowserApiError("NAVIGATION_FAILED", "Navigation returned HTTP 502 (Bad Gateway)", {
          url: safeUrl(finalUrl),
        });
    }
  }

  async loadPage(session, { sessionId, url, waitUntil, timeoutMs }) {
    // Pages still being created hold a slot, so concurrent opens never ask the engine for more
    // pages than the cap allows.
    if (!this.hasPageSlot()) throw this.pageLimitError();
    this.openingPages += 1;
    session.openingPages += 1;
    let page;
    let record;
    try {
      page = await session.context.newPage();
    } catch (error) {
      throw toApiError(error, "PAGE_CREATE_FAILED", session.redactBasic);
    } finally {
      this.openingPages -= 1;
      session.openingPages -= 1;
      if (page) {
        session.unclaimedPages.delete(page);
        // Transfer the reservation to this page before offering slots to other pages.
        record = this.admitPage(session, page);
      }
      for (const candidate of session.unclaimedPages) {
        if (session.unclaimedPages.size <= session.openingPages) break;
        session.unclaimedPages.delete(candidate);
        this.admitPage(session, candidate);
      }
    }
    if (!record) {
      this.getSession(sessionId);
      if (session.pageByHandle.get(page) === null) throw this.pageLimitError();
      throw new BrowserApiError("PAGE_CREATE_FAILED", "The page closed before it could open");
    }
    // Not reported while loading, so a failed open never shows a tab.
    record.loading = true;
    await record.diagnostics.ready;
    if (this.turn.stopped) await this.closePageHandle(record);
    this.turn.check();
    return this.withPage(sessionId, record.pageId, async () => {
      try {
        await this.navigate(session, page, url, { waitUntil, timeout: timeoutMs, signal: this.turn.signal });
      } catch (error) {
        await this.closePageHandle(record);
        throw toApiError(error, "NAVIGATION_FAILED", session.redactBasic);
      }
      if (!this.isPageAllowed(session, record)) {
        const finalUrl = safeUrl(page.url());
        await this.closePageHandle(record);
        throw new BrowserApiError("NAVIGATION_DENIED", "Navigation left the session origin policy", { url: finalUrl });
      }
      record.loading = false;
      this.tab?.add(session, record);
      this.tab?.activity(record.pageId, "navigate");
      return {
        sessionId,
        pageId: record.pageId,
        url: safeUrl(page.url()),
        title: clip(await page.title().then((title) => session.redactBasic?.(title) ?? title).catch(() => ""), 300),
        documentRevision: record.documentRevision,
      };
    });
  }

  async pages({ sessionId }) {
    const session = this.getSession(sessionId);
    return {
      sessionId,
      pages: [...session.pages.values()].map((record) => ({
        pageId: record.pageId,
        url: safeUrl(record.page.url()),
        openerPageId: record.openerPageId,
        documentRevision: record.documentRevision,
        allowed: this.isPageAllowed(session, record),
      })),
      blockedRequestCount: session.blockedRequestCount,
      blockedRequests: [...session.blockedRequests],
    };
  }

  async closePage({ sessionId, pageId }) {
    return this.withPage(sessionId, pageId, async (session, record) => {
      this.tab?.gone(record, "closed");
      await this.closePageHandle(record);
      session.pages.delete(pageId);
      return { outcome: "closed", sessionId, pageId };
    }, { whileStopped: true });
  }

  async closePageHandle(record) {
    record.closing = true;
    await record.page.close().catch(() => {});
  }

  observe(input, { parityLimits } = {}) {
    const { sessionId, pageId } = input;
    return this.withPage(sessionId, pageId,
      (session, record) => observeBrowserPage(this, session, record, input, parityLimits));
  }

  requireFreshTarget(record, expectedSnapshotId, nodeRef) {
    assertApi(expectedSnapshotId, "INVALID_ARGUMENT", "expectedSnapshotId is required for node actions");
    assertApi(nodeRef, "INVALID_ARGUMENT", "action.target.nodeRef is required");
    if (record.lastSnapshotId !== expectedSnapshotId) {
      throw new BrowserApiError("STALE_SNAPSHOT", "The page has changed since that observation", {
        expectedSnapshotId,
        latestSnapshotId: record.lastSnapshotId,
      });
    }
    const handle = record.handles.get(nodeRef);
    assertApi(handle, "NODE_NOT_FOUND", `Unknown node reference: ${nodeRef}`);
    return handle;
  }

  // Element handles keep identity, not meaning. A recycled node (virtual list,
  // keyed re-render) must fail instead of receiving the action.
  async verifyFingerprint(handle, expected, nodeRef, record) {
    if (expected?.semantic) {
      await record.diagnostics.flush();
      return record.semantic.verify(handle, expected.semantic, this.turn.signal);
    }
    const extraReadChars = record.semantic.redactBasic ? BASIC_AUTH_TEXT_HEADROOM : 0;
    const current = await handle.evaluate(readLegacyDescriptor, extraReadChars).catch(() => null);
    const actual = current && { tag: current.tag, role: current.role, name: current.name };
    if (
      !actual ||
      !expected ||
      current.nameWithheld ||
      expected.nameWithheld ||
      actual.tag !== expected.tag ||
      actual.role !== expected.role ||
      actual.name !== expected.name
    ) {
      throw new BrowserApiError("NODE_CHANGED", "The target node no longer matches its observation", {
        nodeRef,
        expected,
        actual,
      });
    }
  }

  async settlePage(page, timeoutMs) {
    const frames = () =>
      page.evaluate(async () => {
        await document.fonts?.ready;
        await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
      });
    const run = async () => {
      try {
        await frames();
      } catch (error) {
        if (!/context was destroyed|navigat/i.test(String(error?.message))) throw error;
        await page.waitForLoadState("domcontentloaded", { timeout: timeoutMs });
        await frames();
      }
    };
    await withTimeout(run(), timeoutMs, "Page did not settle");
  }

  async act({ then, observe = false, action, actions, ...input }) {
    assertApi(
      (action === undefined) !== (actions === undefined),
      "INVALID_ARGUMENT",
      "Pass exactly one of action or actions",
    );
    const result = actions === undefined
      ? await this.actOnce({ ...input, action })
      : await this.actBatch({ ...input, actions });
    const { sessionId, pageId } = input;
    // A stopped batch did not reach the state the condition describes.
    if (then !== undefined && result.outcome === "applied") {
      try {
        const waited = await this.wait({ sessionId, pageId, condition: then });
        result.then = { outcome: waited.outcome, ...(waited.check && { check: waited.check }) };
        result.url = waited.url;
        result.documentRevision = waited.documentRevision;
      } catch (error) {
        const apiError = toApiError(error, "WAIT_FAILED", this.sessions.get(sessionId)?.redactBasic);
        result.then = { outcome: "failed", code: apiError.code, message: apiError.message };
      }
    }
    if (observe) {
      result.observation = await this.observationAfter(sessionId, pageId, observe);
      result.requiresObservation = result.observation.error !== undefined;
    }
    return result;
  }

  // Everything that can be refused before touching the page.
  prepareAction(session, record, expectedSnapshotId, action) {
    if (action.type === "navigate") session.policy.require(action.url);
    else this.assertPageAllowed(session, record);
    if (action.type === "select") {
      assertApi(action.value !== undefined || action.values !== undefined, "INVALID_ARGUMENT", "select requires value or values");
    }
    if (action.type === "fill") {
      assertApi(
        (action.value === undefined) !== (action.secret === undefined),
        "INVALID_ARGUMENT",
        "fill takes exactly one of value or secret",
      );
    }
    const nodeRef = action.target?.nodeRef;
    const named = isNamedTarget(action.target);
    // Actions that have a target unless left to the focused element or the window.
    const needsNode =
      !named &&
      (nodeRef !== undefined || !["navigate", "history", "reload", "scroll", "press", "type"].includes(action.type));
    return {
      action,
      nodeRef,
      handle: needsNode ? this.requireFreshTarget(record, expectedSnapshotId, nodeRef) : null,
      fingerprint: needsNode ? record.fingerprints.get(nodeRef) : named ? targetSummary(action.target) : null,
    };
  }

  // Invalidate before acting: a failed or timed-out action may still have
  // changed the page, so its snapshot must never be reused.
  takeSnapshotHandles(record) {
    const handles = record.handles;
    record.handles = new Map();
    record.fingerprints = new Map();
    record.lastSnapshotId = null;
    record.semanticSnapshot = false;
    return handles;
  }

  async performAction(session, record, { action, nodeRef, handle: observed, fingerprint }, settle) {
    const page = record.page;
    const timeout = action.timeoutMs ?? 10_000;
    const { signal } = this.turn;
    const options = { timeout, signal };
    const navigation = { waitUntil: action.waitUntil ?? "domcontentloaded", timeout, signal };
    record.actionSequence += 1;
    if (observed) await this.verifyFingerprint(observed, fingerprint, nodeRef, record);
    this.turn.check();
    const handle = isNamedTarget(action.target)
      ? await resolveTarget(page, action.target, action, options)
      : observed;
    this.turn.check();
    const sequence = record.actionSequence;
    const tracked = (this.tab || record.cursor) && trackActivity(action.type, handle, session.environment.viewport, (point) => {
      // A window's frames already contain the cursor. Send the activity without a desktop point.
      this.tab?.activity(record.pageId, action.type, record.cursor ? null : point);
      record.cursor?.move(sequence, action.type, point);
    });
    switch (action.type) {
      case "click":
        await handle.click(options);
        break;
      case "fill":
        if (action.secret === undefined) await handle.fill(action.value, options);
        else await fillSecret(this.logins, session, page, handle, action.secret, options);
        break;
      case "type":
        if (handle) await handle.click(options);
        for (const character of action.text) {
          this.turn.check();
          await page.keyboard.type(character);
        }
        break;
      case "press":
        try {
          if (handle) await handle.press(action.key, options);
          else await page.keyboard.press(action.key);
        } catch (error) {
          if (signal.aborted) await releaseKeys(page.keyboard, action.key);
          throw error;
        }
        break;
      case "hover":
        await handle.hover(options);
        break;
      case "check":
        await handle.setChecked(action.checked ?? true, options);
        break;
      case "select":
        await handle.selectOption(action.values ?? action.value, options);
        break;
      case "scroll":
        if (handle) {
          await handle.hover(options);
        } else {
          const { width, height } = session.environment.viewport;
          await page.mouse.move(width / 2, height / 2);
        }
        this.turn.check();
        await page.mouse.wheel(action.deltaX ?? 0, action.deltaY ?? 0);
        break;
      case "navigate":
        await this.navigate(session, page, action.url, navigation);
        break;
      case "history":
        // A same-document entry (pushState) resolves without a response and fires popstate.
        if (action.direction === "back") await page.goBack(navigation);
        else await page.goForward(navigation);
        break;
      case "reload":
        if (action.ignoreCache) await record.diagnostics.reloadIgnoringCache(navigation);
        else await page.reload(navigation);
        break;
      default:
        throw new BrowserApiError("UNSUPPORTED_ACTION", `Unsupported action: ${action.type}`);
    }
    tracked?.();
    // Handles of snapshot nodes are disposed with their snapshot; these are this step's own.
    if (handle && handle !== observed) handle.dispose().catch(() => {});
    if (!this.isPageAllowed(session, record)) {
      throw new BrowserApiError("NAVIGATION_DENIED", "Navigation left the session origin policy", {
        url: safeUrl(page.url()),
      });
    }
    if (settle) await this.settlePage(page, timeout);
    await record.diagnostics.flush();
  }

  // The node acted on, as the snapshot named it, so a transcript can say what was clicked.
  actedTarget(fingerprint, redactBasic) {
    if (!fingerprint) return {};
    const name = fingerprint.name ?? "";
    return { target: { role: fingerprint.role ?? null, name: clip(redactBasic?.(name) ?? name, 120) } };
  }

  actionResult(session, record, { sessionId, pageId, pagesBefore, before }) {
    return {
      outcome: "applied",
      sessionId,
      pageId,
      url: safeUrl(record.page.url()),
      documentRevision: record.documentRevision,
      // What the action committed: a new document, a same-document change (pushState, history
      // traversal within the document, which fires popstate), or nothing.
      navigation: record.diagnostics.navigationSince(before),
      openedPages: [...session.pages.keys()].filter((id) => !pagesBefore.has(id)),
      dialogsDismissed: record.dialogsDismissed,
      logs: record.diagnostics.logSummary(),
      requiresObservation: true,
    };
  }

  async actOnce({ sessionId, pageId, expectedSnapshotId, action, settle = true }) {
    return this.withPage(sessionId, pageId, async (session, record) => {
      const step = this.prepareAction(session, record, expectedSnapshotId, action);
      const handles = this.takeSnapshotHandles(record);
      const pagesBefore = new Set(session.pages.keys());
      const before = record.diagnostics.marker();
      try {
        await this.performAction(session, record, step, settle);
      } catch (error) {
        throw toApiError(error, "ACTION_FAILED", session.redactBasic);
      } finally {
        await disposeHandles(handles);
      }
      return {
        ...this.actionResult(session, record, { sessionId, pageId, pagesBefore, before }),
        ...this.actedTarget(step.fingerprint, session.redactBasic),
      };
    });
  }

  // Node actions of one snapshot, in order. Refs are never re-resolved: each element is the
  // observed one and is verified again before its step. The first failure, or a new document
  // with steps left, stops the batch; nothing is retried.
  async actBatch({ sessionId, pageId, expectedSnapshotId, actions, settle = true }) {
    assertApi(
      actions.every((action) => !["navigate", "history", "reload"].includes(action.type)),
      "INVALID_ARGUMENT",
      "navigate, history and reload cannot be part of actions; pass them as action",
    );
    return this.withPage(sessionId, pageId, async (session, record) => {
      // All of them are checked before the first one runs.
      const prepared = actions.map((action) => this.prepareAction(session, record, expectedSnapshotId, action));
      const handles = this.takeSnapshotHandles(record);
      const pagesBefore = new Set(session.pages.keys());
      const before = record.diagnostics.marker();
      const steps = prepared.map(({ action }) => ({ type: action.type, outcome: "skipped" }));
      let stopped = null;
      try {
        for (const [index, step] of prepared.entries()) {
          this.turn.check();
          if (record.diagnostics.navigationSince(before) === "full-load") {
            stopped = { code: "STALE_SNAPSHOT", message: "A new document loaded before the remaining actions" };
            break;
          }
          Object.assign(steps[index], this.actedTarget(step.fingerprint, session.redactBasic));
          try {
            await this.performAction(session, record, step, settle);
          } catch (error) {
            this.turn.check();
            const apiError = toApiError(error, "ACTION_FAILED", session.redactBasic);
            // Leaving the origin policy is refused outright, as for a single action.
            if (apiError.code === "NAVIGATION_DENIED") throw apiError;
            Object.assign(steps[index], { outcome: "failed", code: apiError.code, message: apiError.message });
            stopped = { code: apiError.code, message: apiError.message };
            break;
          }
          steps[index].outcome = "applied";
        }
      } finally {
        await disposeHandles(handles);
      }
      return {
        ...this.actionResult(session, record, { sessionId, pageId, pagesBefore, before }),
        ...(stopped ? { outcome: "stopped", stopped } : {}),
        steps,
      };
    });
  }

  async wait({ sessionId, pageId, condition, timeoutMs = 10_000 }) {
    let pendingDataRequests = 0;
    const session = this.getSession(sessionId);
    const record = this.getPage(session, pageId);
    const page = record.page;
    if (CHECK_CONDITIONS.has(condition.type)) {
      this.assertPageAllowed(session, record);
      const checked = await waitForCheck(this, session, record, condition, timeoutMs);
      return { ...checked, conditionType: condition.type, url: safeUrl(page.url()), documentRevision: record.documentRevision };
    }
    try {
      switch (condition.type) {
        case "load":
          await page.waitForLoadState(condition.state ?? "domcontentloaded", { timeout: timeoutMs, signal: this.turn.signal });
          break;
        case "text":
          await page.getByText(condition.text, { exact: condition.exact ?? false }).first().waitFor({
            state: condition.state ?? "visible",
            timeout: timeoutMs,
            signal: this.turn.signal,
          });
          break;
        case "url": {
          const { equals, startsWith } = condition;
          assertApi(
            (equals === undefined) !== (startsWith === undefined),
            "INVALID_ARGUMENT",
            "url condition requires exactly one of equals or startsWith",
          );
          const expected = equals === undefined ? null : new URL(equals).href;
          await page.waitForURL(
            (url) => (expected === null ? url.href.startsWith(startsWith) : url.href === expected),
            { timeout: timeoutMs, waitUntil: "commit", signal: this.turn.signal },
          );
          break;
        }
        case "settled":
          // Data under way first, then the frames that draw it. Requests that outlast the
          // timeout are reported rather than failing the call.
          pendingDataRequests = await record.diagnostics.waitForData({ timeoutMs, signal: this.turn.signal });
          await this.settlePage(page, timeoutMs);
          break;
        default:
          throw new BrowserApiError("UNSUPPORTED_WAIT", `Unsupported wait condition: ${condition.type}`);
      }
    } catch (error) {
      const apiError = toApiError(error, "WAIT_FAILED", session.redactBasic);
      // Where the page was, so a timeout needs no further call to understand.
      if (apiError.code === "TIMEOUT") {
        apiError.data = { ...apiError.data, url: safeUrl(page.url()), pendingDataRequests: record.diagnostics.dataRequests.size };
      }
      throw apiError;
    }
    return {
      outcome: pendingDataRequests ? "timed_out" : "satisfied",
      ...(pendingDataRequests ? { pendingDataRequests } : {}),
      conditionType: condition.type,
      url: safeUrl(page.url()),
      documentRevision: record.documentRevision,
    };
  }

  // Diagnostics read buffers kept since the page opened; they never touch the snapshot.
  async logs({ sessionId, pageId, ...query }) {
    const session = this.getSession(sessionId);
    const record = this.getPage(session, pageId);
    this.assertPageAllowed(session, record);
    return record.diagnostics.queryLogs(query, { sessionId, pageId });
  }

  async network({ sessionId, pageId, ...query }) {
    const session = this.getSession(sessionId);
    const record = this.getPage(session, pageId);
    this.assertPageAllowed(session, record);
    return record.diagnostics.queryNetwork(query, { sessionId, pageId });
  }

  async inspect({ sessionId, pageId, selector, target, query, expectedSnapshotId, fields, maxElements, compact, cursor, maxBytes }) {
    assertApi(
      query ? [selector, target, fields, maxElements, expectedSnapshotId].every((value) => value === undefined) :
        (selector === undefined) !== (target === undefined),
      "INVALID_ARGUMENT",
      "inspect requires query alone, or fields and exactly one of selector or target",
    );
    return this.withPage(sessionId, pageId, async (session, record) => {
      this.assertPageAllowed(session, record);
      try {
        if (query) return await inspectSemanticNode(this, session, record, query);
        if (compact) {
          return await inspectCompact(this, record, { sessionId, pageId, selector, target, expectedSnapshotId, fields, maxElements, cursor, maxBytes });
        }
        const options = inspectionOptions(fields, maxElements ?? LIMITS.defaultInspectElements);
        if (target) {
          // Reading leaves the snapshot valid, so its refs stay usable for the next action.
          const handle = this.requireFreshTarget(record, expectedSnapshotId, target.nodeRef);
          await this.verifyFingerprint(handle, record.fingerprints.get(target.nodeRef), target.nodeRef, record);
          return { sessionId, pageId, nodeRef: target.nodeRef, ...(await inspectHandle(handle, options, session.redactBasic)) };
        }
        await assertValidSelector(record.page, selector, "selector");
        const inspect = () => inspectLocator(record.page.locator(`css=${selector}`), options, session.redactBasic);
        const result = await (record.cursor ? record.cursor.withoutCursor(inspect) : inspect());
        return { sessionId, pageId, selector, ...result };
      } catch (error) {
        throw toApiError(error, "INSPECTION_FAILED", session.redactBasic);
      }
    });
  }

  async capture({ sessionId, pageId, label = "capture", image, saveAs, overwrite, ...shot }) {
    assertApi(
      [shot.fullPage || undefined, shot.selector, shot.target].filter((value) => value !== undefined).length <= 1,
      "INVALID_ARGUMENT",
      "Pass at most one of fullPage, selector or target",
    );
    return this.withPage(sessionId, pageId, async (session, record) => {
      this.assertPageAllowed(session, record);
      return this.captureLocked(session, record, { label, snapshotId: null, shot, saveAs, overwrite });
    });
  }

  async captureLocked(session, record, { label, snapshotId, shot = {}, saveAs, overwrite, parityCapture }) {
    assertApi(!session.redactBasic, "BASIC_AUTH_CAPTURE_UNAVAILABLE", "HTTP Basic Auth sessions cannot produce screenshots");
    const { takeScreenshot, saveCapture, isAltered } = await loadPart("capture", () => import("./capture.mjs"));
    let taken;
    try {
      const { page } = record;
      const { window } = session;
      if (window && (await window.bounds(page)).windowState === "minimized") throw minimizedCaptureError();
      const screenshot = async () => {
        let element = null;
        if (shot.target) {
          element = this.requireFreshTarget(record, shot.expectedSnapshotId, shot.target.nodeRef);
          await this.verifyFingerprint(element, record.fingerprints.get(shot.target.nodeRef), shot.target.nodeRef, record);
        } else if (shot.selector !== undefined) {
          await assertValidSelector(page, shot.selector, "selector");
          element = await page.locator(`css=${shot.selector}`).first().elementHandle({ timeout: 5_000 }).catch(() => null);
          assertApi(element, "NODE_NOT_FOUND", `Nothing matches: ${shot.selector}`);
        }
        parityCapture?.signal.throwIfAborted();
        return takeScreenshot(page, { ...shot, element }, session.environment, LIMITS.maxRasterPixels,
          parityCapture?.timeout ?? (window ? WINDOW_SCREENSHOT_MS : undefined), Boolean(parityCapture));
      };
      taken = await (record.cursor && !parityCapture ? record.cursor.withoutCursor(screenshot) : screenshot());
    } catch (error) {
      // The window can be minimized while Chromium is producing the screenshot.
      if (error.name === "TimeoutError" && session.window) {
        const bounds = await session.window.bounds(record.page).catch(() => null);
        if (bounds?.windowState === "minimized") throw minimizedCaptureError();
      }
      throw toApiError(error, "CAPTURE_FAILED");
    }
    parityCapture?.signal.throwIfAborted();
    const { bytes, masked, annotations } = taken;
    const savedAs = saveAs === undefined ? undefined : await saveCapture(bytes, saveAs, overwrite);
    const captureId = `capture-${++this.sequence}`;
    const directory = path.join(this.artifactsDir, session.sessionId);
    await fs.mkdir(directory, { recursive: true, mode: 0o700 });
    const filePath = path.join(directory, `${sanitizeLabel(label)}-${captureId}.png`);
    try {
      await fs.writeFile(filePath, bytes, { mode: 0o600 });
      if (parityCapture) {
        parityCapture.signal.throwIfAborted();
        assertApi(this.sessions.get(session.sessionId) === session, "SESSION_NOT_FOUND", "The parity session closed during capture");
      }
    } catch (error) {
      if (parityCapture) await fs.rm(filePath, { force: true }).catch(() => {});
      throw error;
    }
    const capture = {
      captureId,
      sessionId: session.sessionId,
      pageId: record.pageId,
      snapshotId,
      path: filePath,
      mediaType: "image/png",
      ...pngSize(bytes),
      sha256: digest(bytes),
      url: safeUrl(record.page.url()),
      documentRevision: record.documentRevision,
      actionSequence: record.actionSequence,
      environment: structuredClone(session.environment),
      evidenceContext: structuredClone(session.evidenceContext),
      recordedAt: new Date().toISOString(),
      ...(masked.length ? { masked } : {}),
      ...(annotations ? { annotations } : {}),
      ...(savedAs === undefined ? {} : { savedAs }),
      // Not the plain viewport, so not evidence for visual comparison.
      ...(isAltered(shot) ? { altered: true } : {}),
    };
    this.captures.set(captureId, capture);
    return parityCapture ? capture : this.publicCapture(capture);
  }

  publicCapture(capture) {
    const { path: filePath, ...rest } = capture;
    return this.exposeArtifactPaths ? { ...rest, path: filePath } : structuredClone(rest);
  }

  loadEvidence(side, reference) {
    const stored = this.snapshots.get(reference.snapshotId);
    const capture = this.captures.get(reference.captureId);
    assertApi(stored, "SNAPSHOT_NOT_FOUND", `Unknown snapshot: ${reference.snapshotId}`);
    assertApi(capture, "CAPTURE_NOT_FOUND", `Unknown capture: ${reference.captureId}`);
    assertApi(!capture.altered, "EVIDENCE_MISMATCH", `${side} capture is not a plain viewport capture`);
    assertApi(
      capture.sessionId === stored.sessionId &&
        capture.pageId === stored.pageId &&
        capture.documentRevision === stored.documentRevision &&
        capture.actionSequence === stored.actionSequence,
      "EVIDENCE_MISMATCH",
      `${side} capture was not taken from the same page state as its snapshot`,
      { snapshotId: reference.snapshotId, captureId: reference.captureId },
    );
    return {
      snapshot: { ...stored.snapshot, ariaSnapshotFull: stored.parity
        ? this.parityEvidence.get(reference.snapshotId)?.ariaSnapshotFull ?? null : stored.ariaSnapshotFull },
      capture,
    };
  }

  loadParityEvidence(side, reference) {
    const evidence = this.loadEvidence(side, reference);
    assertApi(evidence.capture.snapshotId === reference.snapshotId &&
      evidence.snapshot.captureId === reference.captureId, "EVIDENCE_MISMATCH",
    `${side} parity requires the capture created with its observation`);
    const entry = this.parityEvidence.get(reference.snapshotId);
    assertApi(entry?.captureId === reference.captureId, "PARITY_EVIDENCE_UNAVAILABLE",
      `${side} private parity evidence is unavailable or expired`);
    assertApi(new URL(evidence.capture.url).origin === new URL(evidence.snapshot.page.url).origin,
      "EVIDENCE_MISMATCH", `${side} capture origin differs from its observation`);
    return { ...evidence, projection: entry.projection, explicitRoot: entry.explicitRoot };
  }

  async compare({ reference, candidate, policy = {}, label = "comparison", detail, maxBytes, parity }) {
    if (parity) return this.parityReports.compare(this, { reference, candidate, label, maxBytes, parity });
    const referenceEvidence = this.loadEvidence("Reference", reference);
    const candidateEvidence = this.loadEvidence("Candidate", candidate);
    const diffId = `diff-${++this.sequence}`;
    const diffPath = path.join(this.artifactsDir, "comparisons", `${sanitizeLabel(label)}-${diffId}.png`);
    const result = await compareSnapshots({
      referenceSnapshot: referenceEvidence.snapshot,
      candidateSnapshot: candidateEvidence.snapshot,
      referenceCapture: referenceEvidence.capture,
      candidateCapture: candidateEvidence.capture,
      diffPath,
      policy,
    });
    if (result.raster) {
      this.diffs.set(diffId, {
        diffId,
        path: diffPath,
        sessionIds: new Set([referenceEvidence.capture.sessionId, candidateEvidence.capture.sessionId]),
      });
      result.raster.diffId = diffId;
      if (!this.exposeArtifactPaths) delete result.raster.diffPath;
    }
    return comparisonReport(result, { detail, maxBytes });
  }

  async compareNative({ reference, candidate, policy = {}, label = "native-comparison", detail, maxBytes }) {
    const { capture } = this.loadEvidence("Reference", reference);
    const bytes = await readNativeCapture(this.nativeCaptureRoot, candidate.path);
    const expected = capture.environment;
    if (JSON.stringify(expected.viewport) !== JSON.stringify(candidate.viewport) ||
        expected.deviceScaleFactor !== candidate.deviceScaleFactor ||
        expected.theme !== candidate.theme) {
      return comparisonReport({
        status: "blocked", mode: "raster-only", environmentMismatch: ["viewport/deviceScaleFactor/theme"],
        policy: { maxPixelMismatchRatio: policy.maxPixelMismatchRatio ?? 0.05 },
      }, { detail, maxBytes });
    }
    const diffId = `diff-${++this.sequence}`;
    const diffPath = path.join(this.artifactsDir, "comparisons", `${sanitizeLabel(label)}-${diffId}.png`);
    const raster = await compareRaster(capture,
      { bytes, environment: { deviceScaleFactor: candidate.deviceScaleFactor } },
      diffPath, policy);
    this.diffs.set(diffId, { diffId, path: diffPath, sessionIds: new Set([capture.sessionId]) });
    raster.diffId = diffId;
    if (!this.exposeArtifactPaths) delete raster.diffPath;
    return comparisonReport({
      status: raster.mismatchRatio < (policy.maxPixelMismatchRatio ?? 0.05) ? "passed" : "failed",
      mode: "raster-only", policy: { pixelThreshold: policy.pixelThreshold ?? 0.1,
        maxPixelMismatchRatio: policy.maxPixelMismatchRatio ?? 0.05 }, raster,
    }, { detail, maxBytes });
  }

  async readArtifact({ captureId, diffId }) {
    const artifact = captureId ? this.captures.get(captureId) : this.diffs.get(diffId);
    assertApi(artifact, "ARTIFACT_NOT_FOUND", "Unknown artifact");
    const bytes = await fs.readFile(artifact.path);
    return { bytes, mediaType: "image/png", ...pngSize(bytes) };
  }

  async purgeSessionEvidence(sessionId) {
    this.parityEvidence.deleteWhere((entry) => entry.sessionId === sessionId || entry.sessionIds?.includes(sessionId));
    for (const [snapshotId, stored] of this.snapshots) {
      if (stored.sessionId === sessionId) this.snapshots.delete(snapshotId);
    }
    for (const [captureId, capture] of this.captures) {
      if (capture.sessionId === sessionId) this.captures.delete(captureId);
    }
    for (const [diffId, diff] of this.diffs) {
      if (!diff.sessionIds.has(sessionId)) continue;
      this.diffs.delete(diffId);
      if (!this.retainArtifacts) await fs.rm(diff.path, { force: true }).catch(() => {});
    }
    if (!this.retainArtifacts) {
      await fs.rm(path.join(this.artifactsDir, sessionId), { recursive: true, force: true }).catch(() => {});
    }
  }

  async closeSession({ sessionId }, reason = "closed") {
    const session = this.sessions.get(sessionId);
    assertApi(session, "SESSION_NOT_FOUND", `Unknown browser session: ${sessionId}`);
    this.sessions.delete(sessionId);
    await Promise.all([...session.pages.values()].map(async (record) => {
      this.tab?.gone(record, reason);
      await Promise.all([this.invalidate(record), record.semantic.clear()]);
    }));
    await session.context?.close().catch(() => {});
    await session.proxy?.close().catch(() => {});
    await this.purgeSessionEvidence(sessionId);
    this.closeWhenIdle();
    return { outcome: "closed", sessionId, blockedRequestCount: session.blockedRequestCount };
  }

  endWindowSession(session, reason) {
    const { sessionId } = session;
    rememberClosed(this.closedWindowSessions, sessionId, reason, LIMITS.maxSessions * 2);
    const cleanup = this.closeSession({ sessionId }, reason).catch(() => {});
    this.windowCleanup.add(cleanup);
    cleanup.finally(() => this.windowCleanup.delete(cleanup));
  }

  /** Closes every session this service opened, or only those created before `createdBefore` (ms). */
  async closeAllSessions({ createdBefore = Infinity } = {}) {
    const closed = [];
    for (const [sessionId, session] of [...this.sessions]) {
      if (session.createdAt >= createdBefore) continue;
      await this.closeSession({ sessionId }, "turn_ended").catch(() => {});
      closed.push(sessionId);
    }
    return { outcome: "closed", sessionIds: closed };
  }

  async dispatch(method, params = {}) {
    const input = parseParams(method, params);
    const session = this.sessions.get(input.sessionId);
    try {
      const result = WHILE_STOPPED.has(method)
        ? await this.route(method, input)
        : await this.turn.run(() => this.route(method, input));
      // This report contains aliases and fixed vocabulary. The environment was
      // redacted before measuring; running substitution again can alter cursors.
      if (method === "visual.compare" && input.parity) return result;
      const redacted = withoutSecrets(result, this.filledSecrets);
      if (method === "browser.observe" && input.parity) {
        redacted.snapshotId = result.snapshotId;
        redacted.captureId = result.captureId;
        redacted.parity = result.parity;
      }
      // View labels were redacted before formatting and measuring. A second
      // substitution could corrupt refs or exceed the byte budget.
      if (result?.view) redacted.view = result.view;
      if (result?.observation?.view) redacted.observation.view = result.observation.view;
      return session?.redactBasic ? scrubBasicReply(redacted, session.redactBasic, session.redactBasicReply) : redacted;
    } catch (error) {
      if (session?.redactBasic || (error instanceof BrowserApiError && this.filledSecrets.size)) {
        const apiError = toApiError(error, "INTERNAL_ERROR", session?.redactBasic);
        const message = withoutSecrets(apiError.message, this.filledSecrets);
        const data = withoutSecrets(apiError.data, this.filledSecrets);
        apiError.message = session?.redactBasic?.(message) ?? message;
        apiError.data = session?.redactBasic ? scrubBasicReply(data, session.redactBasic, session.redactBasicReply) : data;
        throw apiError;
      }
      throw error;
    }
  }

  async route(method, input) {
    switch (method) {
      case "browser.capabilities": return this.capabilities();
      case "browser.protocol.schema": return protocolSchema();
      case "browser.session.create": return this.createSession(input);
      case "browser.session.request": return this.request(input);
      case "browser.session.close": return this.closeSession(input);
      case "browser.login.save": return this.saveLogin(input);
      case "browser.login.list": return this.listLogins();
      case "browser.login.forget": return this.forgetLogin(input);
      case "browser.pages": return this.pages(input);
      case "browser.open": return this.open(input);
      case "browser.page.close": return this.closePage(input);
      case "browser.observe": return this.observe(input);
      case "browser.act": return this.act(input);
      case "browser.wait": return this.wait(input);
      case "browser.capture": return this.capture(input);
      case "browser.logs": return this.logs(input);
      case "browser.network": return this.network(input);
      case "browser.inspect": return this.inspect(input);
      case "visual.compare": return this.compare(input);
      case "visual.compare.native": return this.compareNative(input);
      default: throw new BrowserApiError("METHOD_NOT_FOUND", `Unknown method: ${method}`);
    }
  }

  async close() {
    await this.closeAllSessions();
    this.parityEvidence.clear();
    await this.tab?.close();
    const browser = this.browser ?? (await this.browserPromise?.catch(() => null))?.browser;
    clearTimeout(this.idleTimer);
    this.browser = null;
    this.browserPromise = null;
    await browser?.close().catch(() => {});
    await Promise.all(this.windowCleanup);
    await Promise.all(this.runningBrowsers);
    if (!this.retainArtifacts) {
      // Remove only directories this service created, and only when empty.
      await fs.rmdir(path.join(this.artifactsDir, "comparisons")).catch(() => {});
      await fs.rmdir(this.artifactsDir).catch(() => {});
    }
  }
}
