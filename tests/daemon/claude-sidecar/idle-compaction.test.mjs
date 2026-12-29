// ADR 0139: the daemon's /compact ends as a completed turn without an answer, a failed
// compaction fails it, and a turn reports the lifetime of the cache its requests wrote.
// The sidecar runs against a fake SDK; no provider is called.
import './no-real-claude.mjs';
import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, mkdir, copyFile, writeFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';
import { cacheTtlOf, compactionOutcome, compactionReadings } from '../../../apps/daemon/providers/claude-sidecar/compaction.mjs';

async function fixture(t) {
  const dir = await mkdtemp(path.join(tmpdir(), 'kp-idle-compaction-'));
  for (const name of ['session-usage.mjs', 'authentication.mjs', 'index.mjs', 'transcript.mjs', 'input.mjs', 'tasks.mjs', 'resume.mjs', 'session-delete.mjs', 'review-guard.mjs', 'background-policy.mjs', 'process-barrier.mjs', 'compaction.mjs'])
    await copyFile(fileURLToPath(new URL(`../../../apps/daemon/providers/claude-sidecar/${name}`, import.meta.url)), path.join(dir, name));
  const sdk = path.join(dir, 'node_modules/@anthropic-ai/claude-agent-sdk');
  await mkdir(sdk, { recursive: true });
  await writeFile(path.join(sdk, 'package.json'), JSON.stringify({ type: 'module', main: 'index.mjs' }));
  // As Claude Code answers /compact: a boundary, a status, and a result with no text.
  await writeFile(path.join(sdk, 'index.mjs'), `
    export function query({prompt}) {
      const stream = (async function* () {
        const first = (await prompt[Symbol.asyncIterator]().next()).value;
        const content = first.message.content;
        const text = typeof content === 'string' ? content : content.find(block => block.type === 'text')?.text;
        yield {type:'system', subtype:'init', session_id:'sdk-session'};
        if (text === '/compact') {
          yield {type:'system', subtype:'status', status:'compacting', session_id:'sdk-session'};
          yield {type:'system', subtype:'compact_boundary', session_id:'sdk-session',
                 compact_metadata:{trigger:'manual', pre_tokens:250000, post_tokens:20000}};
          yield {type:'system', subtype:'status', status:null, compact_result:'success', session_id:'sdk-session'};
          yield {type:'result', subtype:'success', result:'', is_error:false, session_id:'sdk-session'};
        } else if (text === '/compact-fails') {
          yield {type:'system', subtype:'status', status:null, compact_result:'failed',
                 compact_error:'too small', session_id:'sdk-session'};
          yield {type:'result', subtype:'success', result:'', is_error:false, session_id:'sdk-session'};
        } else if (text === 'status-only') {
          yield {type:'system', subtype:'status', status:'compacting', session_id:'sdk-session'};
          yield {type:'system', subtype:'status', status:null, compact_result:'success', session_id:'sdk-session'};
          yield {type:'result', subtype:'success', result:'ok', is_error:false, session_id:'sdk-session'};
        } else if (text === 'boundary-only') {
          yield {type:'system', subtype:'compact_boundary', session_id:'sdk-session'};
          yield {type:'result', subtype:'success', result:'ok', is_error:false, session_id:'sdk-session'};
        } else {
          yield {type:'assistant', session_id:'sdk-session', parent_tool_use_id:null,
                 message:{model:'claude', content:[{type:'text', text:'hi'}],
                          usage:{cache_creation:{ephemeral_1h_input_tokens:4000, ephemeral_5m_input_tokens:0}}}};
          yield {type:'result', subtype:'success', result:'hi', is_error:false, session_id:'sdk-session'};
        }
      })();
      // The same size before and after, so only the mark tells the two readings apart.
      stream.getContextUsage = async () => ({ totalTokens: 90000, maxTokens: 200000 });
      return stream;
    }
  `);
  const child = spawn(process.execPath, [path.join(dir, 'index.mjs')], { stdio: ['pipe', 'pipe', 'pipe'] });
  const events = []; let stderr = '';
  child.stderr.on('data', b => stderr += b);
  createInterface({ input: child.stdout }).on('line', l => events.push(JSON.parse(l)));
  t.after(async () => { child.kill(); await rm(dir, { recursive: true, force: true }); });
  const send = value => child.stdin.write(JSON.stringify(value) + '\n');
  const wait = async predicate => {
    for (let i = 0; i < 300; i++) {
      const found = events.find(predicate);
      if (found) return found;
      await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.fail('Missing event: ' + stderr + JSON.stringify(events));
  };
  return { send, wait, events, dir };
}

const completion = f => f.wait(e => e.params?.type === 'turn.completed');

test('a compaction turn completes without an answer and shows the compaction', async t => {
  const f = await fixture(t);
  f.send({ id: 1, method: 'turn/start', params: { sessionId: 's', cwd: f.dir, prompt: '/compact', compact: true, resume: 'sdk-session' } });
  const done = await completion(f);
  assert.equal(done.params.payload.status, 'completed');
  assert.equal(f.events.some(e => e.params?.type === 'runtime.error'), false);
  assert.ok(f.events.some(e => e.params?.payload?.item?.type === 'contextCompaction'));
});

test('a compaction the provider could not do fails its turn', async t => {
  const f = await fixture(t);
  f.send({ id: 1, method: 'turn/start', params: { sessionId: 's', cwd: f.dir, prompt: '/compact-fails', compact: true, resume: 'sdk-session' } });
  assert.equal((await completion(f)).params.payload.status, 'failed');
});

test('a turn reports the lifetime of the cache it wrote', async t => {
  const f = await fixture(t);
  f.send({ id: 1, method: 'turn/start', params: { sessionId: 's', cwd: f.dir, prompt: 'hello' } });
  const done = await completion(f);
  assert.equal(done.params.payload.status, 'completed');
  assert.equal(done.params.payload.cache_ttl, '1h');
});

test('cache lifetime and compaction outcome are read from SDK messages', () => {
  const assistant = written => ({ type: 'assistant', parent_tool_use_id: null, message: { usage: { cache_creation: written } } });
  assert.equal(cacheTtlOf(assistant({ ephemeral_1h_input_tokens: 10, ephemeral_5m_input_tokens: 5 })), '1h');
  assert.equal(cacheTtlOf(assistant({ ephemeral_1h_input_tokens: 0, ephemeral_5m_input_tokens: 5 })), '5m');
  assert.equal(cacheTtlOf(assistant({ ephemeral_1h_input_tokens: 0, ephemeral_5m_input_tokens: 0 })), '');
  assert.equal(cacheTtlOf({ ...assistant({ ephemeral_1h_input_tokens: 10 }), parent_tool_use_id: 'tool' }), '');
  assert.equal(cacheTtlOf({ type: 'result' }), '');
  assert.equal(compactionOutcome({ type: 'system', subtype: 'compact_boundary' }), 'success');
  assert.equal(compactionOutcome({ type: 'system', subtype: 'status', compact_result: 'failed' }), 'failed');
  assert.equal(compactionOutcome({ type: 'system', subtype: 'status', status: 'compacting' }), '');
});

test('the size read after a compaction is told and marked even when it did not change', async t => {
  const f = await fixture(t);
  const readings = () => f.events.filter(e => e.params?.type === 'usage.context');
  f.send({ id: 1, method: 'turn/start', params: { sessionId: 's', cwd: f.dir, prompt: 'hello' } });
  await completion(f);
  assert.equal(readings().length, 1);
  assert.equal(readings()[0].params.payload.after_compaction, undefined);
  f.send({ id: 2, method: 'turn/start', params: { sessionId: 's', cwd: f.dir, prompt: '/compact', compact: true, resume: 'sdk-session' } });
  await f.wait(e => e.params?.type === 'usage.context' && e.params.payload.after_compaction === true);
  assert.equal(readings().length, 2);
});

test('a probe started before a compaction does not count as a reading after it', () => {
  const readings = compactionReadings();
  const early = readings.started('s');
  readings.compacted('s');
  const late = readings.started('s');
  assert.equal(early(), false);
  assert.equal(late(), true);
  assert.equal(readings.started('s')(), false);
});

test('a compaction confirmed by its status alone still marks the size read after it', async t => {
  const f = await fixture(t);
  f.send({ id: 1, method: 'turn/start', params: { sessionId: 's', cwd: f.dir, prompt: 'status-only' } });
  await completion(f);
  assert.ok(f.events.some(e => e.params?.type === 'usage.context' && e.params.payload.after_compaction === true));
});

test('a boundary and a successful status mark one compaction, in either order', () => {
  const compacting = { type: 'system', subtype: 'status', status: 'compacting' };
  const boundary = { type: 'system', subtype: 'compact_boundary' };
  const success = { type: 'system', subtype: 'status', status: null, compact_result: 'success' };
  const failed = { ...success, compact_result: 'failed' };
  const readings = compactionReadings();
  for (const [first, second] of [[boundary, success], [success, boundary]]) {
    assert.equal(readings.observe('s', compacting), false);
    assert.equal(readings.observe('s', first), true);
    assert.equal(readings.started('s')(), true);
    assert.equal(readings.observe('s', second), false);
    assert.equal(readings.started('s')(), false);
  }
  for (const alone of [boundary, boundary, success, success]) {
    readings.observe('s', compacting);
    assert.equal(readings.observe('s', alone), true);
  }
  readings.started('s')();
  assert.equal(readings.observe('s', failed), false);
  assert.equal(readings.started('s')(), false);
});

test('compactions of two turns are not taken as one, whichever message confirms each', async t => {
  const f = await fixture(t);
  const marked = () => f.events.filter(e => e.params?.type === 'usage.context' && e.params.payload.after_compaction === true);
  const completions = () => f.events.filter(e => e.params?.type === 'turn.completed');
  for (const [index, prompt] of ['status-only', 'boundary-only', 'status-only'].entries()) {
    f.send({ id: index + 1, method: 'turn/start', params: { sessionId: 's', cwd: f.dir, prompt, resume: 'sdk-session' } });
    await f.wait(() => completions().length === index + 1);
    assert.equal(marked().length, index + 1, prompt);
  }
});
