// SPDX-License-Identifier: MPL-2.0
import assert from "node:assert/strict";
import { Client } from "@modelcontextprotocol/client";
import { StdioClientTransport } from "@modelcontextprotocol/client/stdio";
import { measureCall, measureText, wireBytes } from "./accounting.mjs";

class MeasuredTransport extends StdioClientTransport {
  samples = new Map();

  async start() {
    const receive = this.onmessage;
    this.onmessage = (message) => {
      const sample = this.samples.get(message.id);
      if (sample && message.method === undefined) {
        sample.rpcMs = performance.now() - sample.start;
        sample.responseBytes = wireBytes(message);
      }
      receive(message);
    };
    await super.start();
  }

  async send(message, options) {
    if (["tools/list", "tools/call"].includes(message.method)) {
      assert.equal(this.samples.size, 0, "Benchmark calls must be sequential");
      this.samples.set(message.id, { start: performance.now(), requestBytes: wireBytes(message) });
    }
    await super.send(message, options);
  }

  take() {
    const [id, sample] = this.samples.entries().next().value;
    this.samples.delete(id);
    assert.ok(sample.responseBytes > 0);
    const { start, ...wire } = sample;
    return wire;
  }
}

export async function openClient({ appRoot, env, tokenizer }) {
  const client = new Client({ name: "browser-semantic-baseline", version: "1.0.0" });
  const transport = new MeasuredTransport({
    command: process.execPath, args: ["src/mcp.mjs"], cwd: appRoot, env, stderr: "inherit",
  });
  try {
    await client.connect(transport);
    const discovery = await client.listTools();
    assert.equal(discovery.nextCursor, undefined);
    const discoveryWire = transport.take();
    const schemas = discovery.tools.map(({ name, inputSchema }) => {
      const { bytes, tokens } = measureText([JSON.stringify(inputSchema)], tokenizer);
      return { name, inputSchemaBytes: bytes, inputSchemaTokens: tokens };
    }).sort((left, right) => left.name.localeCompare(right.name));

    return {
      schemas, discoveryWire,
      async call(name, args, metrics, options = {}) {
        const result = await client.callTool({ name, arguments: args });
        const call = measureCall(args, result, transport.take(), tokenizer);
        const observation = call.payload.observation;
        const view = (observation ?? call.payload).view;
        metrics.push({
          name, ...call.metrics,
          observations: Number(name === "browser_observe" && !result.isError) + Number(Boolean(observation?.snapshotId)),
          nestedObservations: Number(Boolean(observation?.snapshotId)),
          resets: Number(view?.status === "reset" || Boolean(observation?.error) || call.payload.code === "STALE_SNAPSHOT"),
          sameDocumentResets: Number(view?.status === "reset" && call.payload.navigation === "same-document"),
          resetReason: view?.resetReason,
          continuations: Number(options.continuation === true),
          recoveries: Number(options.recovery === true),
          actionTypes: name === "browser_act" ? (args.actions ?? [args.action]).map(({ type }) => type) : [],
          waitType: (args.condition ?? args.then)?.type,
          waitSite: name === "browser_wait" ? "standalone" : name === "browser_act" ? "nested" : undefined,
        });
        if (options.error) {
          assert.equal(result.isError, true, `${name} should return an MCP error`);
          assert.equal(call.payload.code, options.error);
        } else {
          assert.equal(result.isError, undefined, `${name}: ${call.payload.code ?? ""} ${call.payload.message ?? ""}`);
          assert.equal(observation?.error, undefined, `${name} nested observation failed`);
        }
        return { data: call.payload, imageCount: call.metrics.imageCount };
      },
      close: () => client.close(),
    };
  } catch (error) {
    await client.close();
    throw error;
  }
}
