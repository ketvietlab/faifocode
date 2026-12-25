// Ends a server process: close the browser first, so that Chrome removes its own temporary
// files, but not for ever: Playwright kills a browser still open at exit. A host that does not
// want to wait this long kills the server, and the next start removes what that leaves.
const LIMIT_MS = 30_000;

export function shutdownWith(close, limitMs = LIMIT_MS) {
  let closing = null;
  const shutdown = () => {
    closing ??= (async () => {
      const limit = new Promise((resolve) => setTimeout(resolve, limitMs).unref());
      await Promise.race([close(), limit]).catch(() => {});
      process.exit(0);
    })();
    return closing;
  };
  // Not `once`: a repeated signal would then end the process in the middle of closing.
  for (const signal of ["SIGINT", "SIGTERM", "SIGHUP"]) process.on(signal, shutdown);
  return shutdown;
}
