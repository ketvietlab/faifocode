import assert from "node:assert/strict";
import test from "node:test";
import { ClaudeTranscript } from "../../../apps/daemon/providers/claude-sidecar/transcript.mjs";

// The start and end events a client reads to say what a turn is doing.
function record() {
  const events = [];
  const transcript = new ClaudeTranscript("turn-1", (type, payload) => events.push({ type, payload }));
  const of = (kind) => events.filter(({ payload }) => payload.item_type === kind)
    .map(({ type, payload }) => [type, payload.item_id, payload.item.status]);
  return { transcript, events, of };
}

const stream = (event, parent) => ({ type: "stream_event", event, ...(parent ? { parent_tool_use_id: parent } : {}) });
const status = (fields) => ({ type: "system", subtype: "status", ...fields });
const boundary = { type: "system", subtype: "compact_boundary" };
const block = (index, type, fields = {}) => stream({ type: "content_block_start", index, content_block: { type, ...fields } });
const stop = (index) => stream({ type: "content_block_stop", index });

for (const [order, messages] of [
  ["boundary then result", [boundary, status({ status: null, compact_result: "success" })]],
  ["result then boundary", [status({ status: null, compact_result: "success" }), boundary]],
]) {
  test(`a compaction is one item from start to end (${order})`, () => {
    const { transcript, of } = record();
    transcript.accept(status({ status: "compacting" }));
    transcript.accept(status({ status: "compacting" }));
    for (const message of messages) transcript.accept(message);
    transcript.finish();
    assert.deepEqual(of("contextCompaction"), [
      ["item.started", "turn-1-compact-1", "inProgress"],
      ["item.completed", "turn-1-compact-1", "completed"],
    ]);
  });
}

test("a failed or unfinished compaction is closed, never left running", () => {
  const cases = [
    [(t) => t.accept(status({ status: null, compact_result: "failed" })), false, "failed"],
    [() => {}, true, "interrupted"],
    [() => {}, false, "failed"],
  ];
  for (const [during, interrupted, expected] of cases) {
    const { transcript, of } = record();
    transcript.accept(status({ status: "compacting" }));
    during(transcript);
    transcript.finish(interrupted);
    assert.deepEqual(of("contextCompaction").map((event) => [event[0], event[2]]),
      [["item.started", "inProgress"], ["item.completed", expected]]);
  }
});

test("a boundary without a start signal is reported as before", () => {
  const { transcript, events } = record();
  transcript.accept(boundary);
  transcript.accept(boundary);
  assert.deepEqual(events.map(({ type, payload }) => [type, payload.item]), [
    ["item.completed", { id: "turn-1-compact-1", type: "contextCompaction" }],
    ["item.completed", { id: "turn-1-compact-2", type: "contextCompaction" }],
  ]);
});

test("a thought is one start and one end that carry no text or signature", () => {
  const { transcript, events, of } = record();
  transcript.accept(stream({ type: "message_start", message: { id: "msg_a" } }));
  transcript.accept(block(0, "thinking", { thinking: "SECRET-thought" }));
  for (const delta of [{ type: "thinking_delta", thinking: "SECRET-more" }, { type: "signature_delta", signature: "SECRET-signature" }])
    transcript.accept(stream({ type: "content_block_delta", index: 0, delta }));
  transcript.accept({ type: "assistant", message: { id: "msg_a",
    content: [{ type: "thinking", thinking: "SECRET-thought", signature: "SECRET-signature" }] } });
  transcript.accept(stop(0));
  transcript.accept(block(1, "redacted_thinking", { data: "SECRET-redacted" }));
  transcript.accept(stop(1));
  transcript.finish();
  assert.deepEqual(of("reasoning"), [
    ["item.started", "turn-1-thought-1", "inProgress"],
    ["item.completed", "turn-1-thought-1", "completed"],
    ["item.started", "turn-1-thought-2", "inProgress"],
    ["item.completed", "turn-1-thought-2", "completed"],
  ]);
  assert.equal(events.length, 4);
  assert.ok(events.every(({ payload }) => payload.item.statusOnly === true));
  assert.ok(!JSON.stringify(events).includes("SECRET"));
});

test("a subagent's thought does not change the main turn", () => {
  const { transcript, events } = record();
  transcript.accept(stream({ type: "content_block_start", index: 0, content_block: { type: "thinking" } }, "agent-1"));
  transcript.accept(stream({ type: "content_block_stop", index: 0 }, "agent-1"));
  assert.deepEqual(events, []);
});

test("a thought whose end never streams is closed by what follows", () => {
  for (const [next, expected] of [
    [(t) => t.accept(block(1, "text", { text: "" })), "completed"],
    [(t) => t.accept(stream({ type: "message_start", message: { id: "msg_b" } })), "completed"],
    [(t) => t.finish(true), "interrupted"],
  ]) {
    const { transcript, of } = record();
    transcript.accept(block(0, "thinking"));
    next(transcript);
    assert.deepEqual(of("reasoning").at(-1), ["item.completed", "turn-1-thought-1", expected]);
  }
});
