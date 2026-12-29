// ADR 0139: what the sidecar reads for the daemon's idle compaction.

// The lifetime of the prompt cache a top-level model request wrote: "1h", "5m", or "" when
// it wrote none (a request that only reads the cache says nothing about its lifetime).
export function cacheTtlOf(message) {
  if (message?.type !== "assistant" || message.parent_tool_use_id) return "";
  const written = message.message?.usage?.cache_creation;
  if (!written || typeof written !== "object") return "";
  if (Number(written.ephemeral_1h_input_tokens) > 0) return "1h";
  if (Number(written.ephemeral_5m_input_tokens) > 0) return "5m";
  return "";
}

// Which context readings were taken after a compaction. A probe that started before the
// compaction may answer after it, so a reading says which side it is on by when it started.
export function compactionReadings() {
  const unread = new Map();
  return {
    compacted(sessionId) {
      unread.set(sessionId, Symbol("compaction"));
    },
    // Call when a probe starts; call the result with its answer: true for the first answer of
    // a probe started after the last compaction.
    started(sessionId) {
      const compaction = unread.get(sessionId);
      return () => compaction !== undefined && unread.get(sessionId) === compaction &&
        unread.delete(sessionId);
    },
  };
}

// How a /compact the daemon asked for ended: "success", "failed", or "" while it runs.
export function compactionOutcome(message) {
  if (message?.type !== "system") return "";
  if (message.subtype === "compact_boundary") return "success";
  if (message.subtype === "status" && (message.compact_result === "success" || message.compact_result === "failed"))
    return message.compact_result;
  return "";
}
