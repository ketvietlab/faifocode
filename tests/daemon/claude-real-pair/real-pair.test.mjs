// The sidecar's contract with a real Claude Agent SDK and Claude Code pair, against a local
// stand-in for the API: no account, no quota. Not part of the default suite because it needs the
// pair's real files; see docs/testing.md. A pair is listed in claude-pairs.json only after this
// passes with it.
//
//   FAIFOCODE_REAL_CLAUDE_PAIR=<folder with node_modules/@anthropic-ai/...> \
//   [FAIFOCODE_REAL_CLAUDE_OLDER_PAIR=<folder>] node --test tests/daemon/claude-real-pair/*.test.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { existsSync } from 'node:fs';
import { mkdtemp, mkdir, realpath, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';

const currentPair = process.env.FAIFOCODE_REAL_CLAUDE_PAIR || '';
const olderPair = process.env.FAIFOCODE_REAL_CLAUDE_OLDER_PAIR || '';
const sidecar = fileURLToPath(new URL('../../../apps/daemon/providers/claude-sidecar/index.mjs', import.meta.url));
const skip = currentPair ? false : 'set FAIFOCODE_REAL_CLAUDE_PAIR';

// On macOS the sidecar and Claude Code run with no network beyond loopback and no Keychain, so
// a mistake here cannot reach the real API.
const offline = `(version 1)(allow default)(deny network*)
(allow network* (local ip "localhost:*"))(allow network* (remote ip "localhost:*"))
(allow network* (remote unix-socket))
(deny mach-lookup (global-name "com.apple.SecurityServer") (global-name "com.apple.securityd.xpc"))
(deny network-outbound (remote unix-socket (path-literal "/private/var/run/mDNSResponder")))`;

function executableOf(pair) {
  const system = { darwin: 'darwin', linux: 'linux', win32: 'win32' }[process.platform];
  return path.join(pair, 'node_modules/@anthropic-ai', `claude-agent-sdk-${system}-${process.arch}`,
    process.platform === 'win32' ? 'claude.exe' : 'claude');
}

// The stand-in API: a prompt with RUN_TOOL or RUN_BACKGROUND asks for a Bash call, everything
// else is answered in text.
async function standIn(t) {
  const requests = [];
  let count = 0;
  const server = http.createServer((request, response) => {
    let body = '';
    request.on('data', chunk => body += chunk);
    request.on('end', () => {
      const url = request.url.split('?')[0];
      if (url !== '/v1/messages') {
        const counting = url.endsWith('/count_tokens');
        response.writeHead(counting ? 200 : 404, { 'content-type': 'application/json' });
        return response.end(JSON.stringify(counting ? { input_tokens: 10 } : {}));
      }
      const json = JSON.parse(body);
      requests.push(json);
      // Claude Code adds system messages of its own after the prompt or a tool's result.
      const last = JSON.stringify(json.messages.findLast(message => message.role !== 'system').content);
      const tool = /RUN_(TOOL|BACKGROUND) (\S+?)\.marker/.exec(last);
      const block = tool && !last.includes('tool_result')
        ? { type: 'tool_use', id: `toolu_${++count}`, name: 'Bash',
            input: { command: `sh -c 'touch ${tool[2]}.marker'`, description: 'marker',
              ...(tool[1] === 'BACKGROUND' ? { run_in_background: true } : {}) } }
        : { type: 'text', text: `stand-in reply ${json.messages.length}` };
      const events = [
        { type: 'message_start', message: { id: `msg_${++count}`, type: 'message', role: 'assistant',
          model: json.model, content: [], stop_reason: null, stop_sequence: null,
          usage: { input_tokens: 10, output_tokens: 1 } } },
        { type: 'content_block_start', index: 0,
          content_block: block.type === 'text' ? { type: 'text', text: '' } : { ...block, input: {} } },
        { type: 'content_block_delta', index: 0, delta: block.type === 'text'
          ? { type: 'text_delta', text: block.text }
          : { type: 'input_json_delta', partial_json: JSON.stringify(block.input) } },
        { type: 'content_block_stop', index: 0 },
        { type: 'message_delta', delta: { stop_reason: block.type === 'text' ? 'end_turn' : 'tool_use',
          stop_sequence: null }, usage: { output_tokens: 5 } },
        { type: 'message_stop' },
      ];
      response.writeHead(200, { 'content-type': 'text/event-stream' });
      for (const event of events) response.write(`event: ${event.type}\ndata: ${JSON.stringify(event)}\n\n`);
      response.end();
    });
  });
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  t.after(() => { server.closeAllConnections(); server.close(); });
  return { url: `http://127.0.0.1:${server.address().port}`, requests };
}

async function workspace(t) {
  // The real path: Windows may hand out an 8.3 name, which Claude Code expands when it stores a
  // session and the SDK's fork does not.
  const root = await realpath(await mkdtemp(path.join(tmpdir(), 'kp-real-pair-')));
  const home = path.join(root, 'home');
  const cwd = path.join(root, 'work');
  await mkdir(home);
  await mkdir(cwd);
  // Removed after the sidecars stop: after() runs in the order registered.
  t.after(() => rm(root, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 }));
  return { home, cwd };
}

function startSidecar(t, pair, api, { home }, executable = executableOf(pair)) {
  const env = {
    PATH: process.platform === 'win32' ? process.env.PATH : '/usr/bin:/bin',
    ...(process.platform === 'win32' ? { SystemRoot: process.env.SystemRoot, TEMP: process.env.TEMP } : {}),
    HOME: home, USERPROFILE: home, TMPDIR: tmpdir(), CLAUDE_CONFIG_DIR: path.join(home, 'config'),
    ANTHROPIC_BASE_URL: api.url, ANTHROPIC_API_KEY: 'stand-in-key',
    CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC: '1', DISABLE_AUTOUPDATER: '1', DISABLE_UPDATES: '1',
    FAIFOCODE_CLAUDE_PAIR: path.resolve(pair),
    FAIFOCODE_CLAUDE_EXECUTABLE: path.resolve(executable),
  };
  const command = process.platform === 'darwin'
    ? ['/usr/bin/sandbox-exec', '-p', offline, process.execPath, sidecar]
    : [process.execPath, sidecar];
  const child = spawn(command[0], command.slice(1), { env, stdio: ['pipe', 'pipe', 'pipe'] });
  const events = [];
  let stderr = '';
  let next = 0;
  child.stderr.on('data', chunk => stderr += chunk);
  createInterface({ input: child.stdout }).on('line', line => events.push(JSON.parse(line)));
  t.after(async () => {
    child.stdin.end();
    child.kill();
    if (child.exitCode === null) await new Promise(resolve => child.once('exit', resolve));
  });
  const send = value => child.stdin.write(JSON.stringify(value) + '\n');
  const wait = async predicate => {
    for (let i = 0; i < 3000; i++) {
      const found = events.find(predicate);
      if (found) return found;
      await new Promise(resolve => setTimeout(resolve, 20));
    }
    assert.fail(`Missing event. stderr: ${stderr.slice(-4000)} events: ${JSON.stringify(events.slice(-20))}`);
  };
  const call = async (method, params) => {
    const id = `call-${++next}`;
    send({ id, method, params });
    const answer = await wait(e => e.id === id && !e.method);
    assert.ok(!answer.error, `${method}: ${JSON.stringify(answer.error)}`);
    return answer.result;
  };
  // Runs one turn; `allow` answers its permission requests.
  const turn = async (params, { allow = true } = {}) => {
    const from = events.length;
    const result = await call('turn/start', { model: 'sonnet', ...params });
    const asked = [];
    for (;;) {
      const event = await wait(e => !e.seen && events.indexOf(e) >= from &&
        (e.method === 'permission.request' ||
          (e.method === 'event' && e.params.sessionId === params.sessionId && e.params.type === 'turn.completed')));
      event.seen = true;
      if (event.method === 'permission.request') {
        asked.push(event.params.tool);
        send({ id: event.id, result: { allow } });
        continue;
      }
      const seen = events.slice(from).filter(e => e.method === 'event').map(e => e.params);
      return { asked, seen, turnId: result.turn.id, status: event.params.payload.status,
        threadId: event.params.payload.thread_id, errors: seen.filter(e => e.type === 'runtime.error') };
    }
  };
  return { call, turn, send, wait };
}

const completed = result => assert.equal(result.status, 'completed', JSON.stringify(result.errors));

for (const [label, pair] of [['current', currentPair], ['older', olderPair]]) {
  const skipped = pair ? false : `set FAIFOCODE_REAL_CLAUDE_${label === 'older' ? 'OLDER_' : ''}PAIR`;

  test(`${label} pair: the permission callback decides what runs`, { skip: skipped }, async t => {
    const space = await workspace(t);
    const claude = startSidecar(t, pair, await standIn(t), space);
    const base = { sessionId: 's', cwd: space.cwd, permission: 'workspace-write' };
    // Claude Code allows plain file commands in this mode by itself; a shell is asked about.
    const denied = await claude.turn({ ...base, prompt: 'RUN_TOOL denied.marker' }, { allow: false });
    completed(denied);
    assert.deepEqual(denied.asked, ['Bash']);
    assert.ok(!existsSync(path.join(space.cwd, 'denied.marker')));
    const allowed = await claude.turn({ ...base, prompt: 'RUN_TOOL allowed.marker', resume: denied.threadId });
    completed(allowed);
    assert.deepEqual(allowed.asked, ['Bash']);
    assert.ok(existsSync(path.join(space.cwd, 'allowed.marker')));
  });

  test(`${label} pair: a review refuses a write without asking`, { skip: skipped }, async t => {
    const space = await workspace(t);
    const api = await standIn(t);
    const claude = startSidecar(t, pair, api, space);
    const review = await claude.turn({ sessionId: 'r', cwd: space.cwd, permission: 'workspace-write',
      reviewGuard: true, prompt: 'RUN_TOOL review.marker' });
    completed(review);
    assert.deepEqual(review.asked, []);
    assert.ok(!existsSync(path.join(space.cwd, 'review.marker')));
  });

  test(`${label} pair: native background commands stay disabled`, { skip: skipped }, async t => {
    const space = await workspace(t);
    const api = await standIn(t);
    const claude = startSidecar(t, pair, api, space);
    const result = await claude.turn({ sessionId: 'b', cwd: space.cwd, permission: 'danger-full-access',
      prompt: 'RUN_BACKGROUND background.marker' });
    completed(result);
    assert.ok(!existsSync(path.join(space.cwd, 'background.marker')));
    assert.ok(!result.seen.some(e => e.type === 'tasks.changed' && e.payload.tasks?.length));
    const results = api.requests.at(-1).messages
      .flatMap(message => Array.isArray(message.content) ? message.content : [])
      .filter(block => block.type === 'tool_result');
    assert.equal(results.length, 1);
    // The CLI drops the parameter from Bash, so asking for it is an error and nothing starts.
    assert.equal(results[0].is_error, true);
    assert.match(JSON.stringify(results[0]), /run_in_background|background tasks and subagents are disabled/);
  });

  test(`${label} pair: resume, fork and compaction keep the conversation`, { skip: skipped }, async t => {
    const space = await workspace(t);
    const api = await standIn(t);
    const claude = startSidecar(t, pair, api, space);
    const base = { sessionId: 'c', cwd: space.cwd, permission: 'workspace-write' };
    const first = await claude.turn({ ...base, prompt: 'remember MARK-ONE' });
    completed(first);
    completed(await claude.turn({ ...base, prompt: 'and again', resume: first.threadId }));
    assert.match(JSON.stringify(api.requests.at(-1).messages), /MARK-ONE/);
    const fork = (await claude.call('thread/fork', { threadId: first.threadId, cwd: space.cwd })).thread.id;
    assert.notEqual(fork, first.threadId);
    completed(await claude.turn({ ...base, sessionId: 'f', prompt: 'in the fork', resume: fork }));
    assert.match(JSON.stringify(api.requests.at(-1).messages), /MARK-ONE/);
    const compacted = await claude.turn({ ...base, prompt: '/compact', compact: true, resume: first.threadId });
    completed(compacted);
    completed(await claude.turn({ ...base, prompt: 'after compaction', resume: compacted.threadId }));
  });
}

// What a `noexec` mount or security software does: the file is there and cannot be run.
test('a program that cannot be run fails the start and names it',
  { skip: skip || (process.platform === 'win32' ? 'POSIX permissions' : false) }, async t => {
    const space = await workspace(t);
    const blocked = path.join(space.cwd, 'claude-blocked');
    await writeFile(blocked, '#!/bin/sh\nexit 0\n', { mode: 0o644 });
    const claude = startSidecar(t, currentPair, await standIn(t), space, blocked);
    claude.send({ id: 'blocked', method: 'turn/start', params: { model: 'sonnet', sessionId: 'x',
      cwd: space.cwd, permission: 'workspace-write', prompt: 'hello' } });
    const failed = await claude.wait(event => (event.id === 'blocked' && event.error) ||
      event.params?.type === 'runtime.error' ||
      (event.params?.type === 'turn.completed' && event.params.payload.status !== 'completed'));
    assert.match(JSON.stringify(failed), /claude-blocked/);
  });

test('a conversation of the current pair continues on the older one',
  { skip: skip || (olderPair ? false : 'set FAIFOCODE_REAL_CLAUDE_OLDER_PAIR') }, async t => {
    const space = await workspace(t);
    const api = await standIn(t);
    const base = { sessionId: 's', cwd: space.cwd, permission: 'workspace-write' };
    const newer = startSidecar(t, currentPair, api, space);
    const first = await newer.turn({ ...base, prompt: 'remember MARK-NEW' });
    completed(first);
    const older = startSidecar(t, olderPair, api, space);
    completed(await older.turn({ ...base, prompt: 'continue', resume: first.threadId }));
    assert.match(JSON.stringify(api.requests.at(-1).messages), /MARK-NEW/);
  });
