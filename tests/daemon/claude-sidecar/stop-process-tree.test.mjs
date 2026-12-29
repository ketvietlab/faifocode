// Stop on Windows (`cliProcessTree`): the sidecar asks FaifoEngine to end the CLI's job and
// reports the turn stopped only after the answer. A stand-in engine and SDK, any platform.
import './no-real-claude.mjs';
import test from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { createInterface } from 'node:readline';
import { mkdtemp, mkdir, readFile, writeFile, copyFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const source = fileURLToPath(new URL('../../../apps/daemon/providers/claude-sidecar/', import.meta.url));

// The CLI only waits for its stdin to end. A prompt's text picks how the query behaves.
const sdk = String.raw`
import { appendFileSync } from 'node:fs';
const note = entry => appendFileSync(process.env.FIXTURE_LOG, JSON.stringify(entry)+'\n');
export function query({prompt,options}) {
  note({event:'query'});
  let child=null;
  const spawnCli=()=>{
    const launch={command:process.execPath,args:['-e',"process.stdin.resume();process.stdin.on('end',()=>process.exit(0));"],
      cwd:options.cwd,env:process.env,signal:new AbortController().signal};
    child=options.spawnClaudeCodeProcess?.(launch);
  };
  spawnCli();
  const aborted=new Promise(resolve=>options.abortController.signal.addEventListener('abort',resolve,{once:true}));
  let interrupted;
  const interrupt=new Promise(resolve=>{interrupted=resolve;});
  return {
    async initializationResult() { return {hook_on_failure_supported:true}; },
    async setMcpServers() { return {errors:{}}; },
    async mcpServerStatus() { return [{name:'faifocode_agents',status:'connected'}]; },
    async interrupt() { note({event:'interrupt'}); interrupted(); },
    close() { child?.stdin.end(); },
    async *[Symbol.asyncIterator]() {
      for await (const message of prompt) {
        const text=message.message.content;
        note({event:'prompt',text});
        yield {type:'system',subtype:'init',session_id:'history'};
        yield {type:'stream_event',event:{type:'message_start',message:{model:'fixture-model'}}};
        const result={type:'result',subtype:'success',session_id:'history',user_message_uuid:message.uuid,result:'ok'};
        if (text==='plain') { yield result; continue; }
        if (text==='background') {
          yield {type:'system',subtype:'task_started',task_id:'task-1',task_type:'local_bash',is_backgrounded:true};
          await interrupt;
          yield result;
          continue;
        }
        if (text==='stubborn') await new Promise(()=>{});
        await aborted;
        note({event:'aborted'});
        throw new Error('aborted');
      }
    },
  };
}
`;

// `engine` answers the sidecar's cli/ requests: true, false, or null for no answer.
async function fixture(engine = {}) {
  const answers = { attach: true, terminate: true, ...engine };
  const directory = await mkdtemp(path.join(tmpdir(), 'kp-claude-stop-'));
  for (const name of ['index.mjs', 'authentication.mjs', 'transcript.mjs', 'input.mjs', 'tasks.mjs',
    'resume.mjs', 'session-delete.mjs', 'session-usage.mjs', 'review-guard.mjs',
    'background-policy.mjs', 'process-barrier.mjs', 'compaction.mjs'])
    await copyFile(path.join(source, name), path.join(directory, name));
  const pkg = path.join(directory, 'node_modules/@anthropic-ai/claude-agent-sdk');
  await mkdir(pkg, { recursive: true });
  await writeFile(path.join(pkg, 'package.json'), JSON.stringify({ type: 'module', exports: './sdk.mjs' }));
  await writeFile(path.join(pkg, 'sdk.mjs'), sdk);
  const log = path.join(directory, 'events.jsonl');
  await writeFile(log, '');
  const sidecar = spawn(process.execPath, [path.join(directory, 'index.mjs')], {
    env: { ...process.env, FIXTURE_LOG: log }, stdio: ['pipe', 'pipe', 'pipe'],
  });
  sidecar.stderr.resume();
  const messages = [];
  const held = [];
  const write = message => sidecar.stdin.write(JSON.stringify(message) + '\n');
  const reply = (message, value) => write({ id: message.id,
    result: message.method === 'cli/attach' ? { attached: value } : { terminated: value } });
  createInterface({ input: sidecar.stdout }).on('line', line => {
    const message = JSON.parse(line);
    messages.push(message);
    const kind = message.method?.startsWith('cli/') ? message.method.slice(4) : '';
    if (kind !== 'attach' && kind !== 'terminate') return;
    if (answers[kind] === 'hold') held.push(message);
    else if (answers[kind] !== null) reply(message, answers[kind]);
  });
  let next = 0;
  const call = (method, params) => { const id = ++next; write({ id, method, params: { sessionId: 's', ...params } }); return id; };
  const until = async (predicate, timeoutMs = 5000) => {
    const deadline = Date.now() + timeoutMs;
    while (!messages.some(predicate) && Date.now() < deadline) await new Promise(resolve => setTimeout(resolve, 10));
    assert.ok(messages.some(predicate), 'sidecar message missing: ' + JSON.stringify(messages));
    return messages.find(predicate);
  };
  const events = type => messages.filter(message => message.params?.type === type).map(message => message.params.payload);
  const requests = method => messages.filter(message => message.method === method);
  const noted = async () => (await readFile(log, 'utf8')).split('\n').filter(Boolean).map(JSON.parse);
  return {
    messages, held, reply, events, requests, noted, until,
    start(prompt, params = {}) {
      return call('turn/start', { cwd: directory, prompt, cliProcessTree: true, ...params });
    },
    stop() { return call('turn/interrupt', {}); },
    // What the daemon sends for a Stop it still keeps: the turn has not answered yet.
    giveUpStart() { write({ method: 'turn/stop_starting', params: { sessionId: 's' } }); },
    // The turn is running: its prompt reached the model.
    async running(text) {
      const deadline = Date.now() + 5000;
      while (!(await noted()).some(entry => entry.event === 'prompt' && entry.text === text)) {
        assert.ok(Date.now() < deadline, 'prompt never sent');
        await new Promise(resolve => setTimeout(resolve, 10));
      }
    },
    completed(count, timeoutMs) {
      return this.until(() => events('turn.completed').length >= count, timeoutMs);
    },
    async close() {
      sidecar.stdin.end();
      if (sidecar.exitCode === null) { sidecar.kill(); await once(sidecar, 'exit'); }
      await rm(directory, { recursive: true, force: true });
    },
  };
}

test('a Stop ends the CLI job first and reports the turn stopped after the answer', async () => {
  const f = await fixture({ terminate: 'hold' });
  try {
    f.start('hang');
    await f.running('hang');
    f.stop();
    await f.until(message => message.method === 'cli/terminate');
    f.stop();
    await new Promise(resolve => setTimeout(resolve, 200));
    assert.equal(f.events('turn.completed').length, 0, 'stopped before the job was ended');
    assert.equal((await f.noted()).some(entry => entry.event === 'aborted'), false);
    f.reply(f.held[0], true);
    await f.completed(1);
    assert.equal(f.events('turn.completed')[0].status, 'interrupted');
    assert.equal(f.requests('cli/terminate').length, 1, 'a second Stop asked again');
    assert.equal(f.events('provider.runtime').length, 0);
    assert.equal(f.events('runtime.error').length, 0);
    await f.until(message => message.method === 'cli/release');
    // The conversation takes its next turn.
    f.start('plain', { resume: 'history' });
    await f.completed(2);
    assert.equal(f.events('turn.completed')[1].status, 'completed');
  } finally { await f.close(); }
});

for (const [name, engine] of [['no job', { attach: false }], ['no answer about the job', { terminate: null }],
  ['processes left in the job', { terminate: false }]]) {
  test(`a Stop with ${name} still ends the turn and says a command may be running`, async () => {
    const f = await fixture(engine);
    try {
      f.start('hang');
      await f.running('hang');
      const pressed = Date.now();
      f.stop();
      await f.completed(1, 10000);
      assert.ok(Date.now() - pressed < 10000);
      assert.equal(f.events('turn.completed')[0].status, 'interrupted');
      assert.match(f.events('provider.runtime')[0].message, /may still be running/);
    } finally { await f.close(); }
  });
}

test('a query that never ends is left after the Stop limit', { timeout: 40000 }, async () => {
  const f = await fixture();
  try {
    f.start('stubborn');
    await f.running('stubborn');
    const pressed = Date.now();
    f.stop();
    await f.completed(1, 25000);
    assert.ok(Date.now() - pressed < 20000);
    assert.equal(f.events('turn.completed')[0].status, 'interrupted');
  } finally { await f.close(); }
});

for (const managed of [false, true]) {
  test(`a Stop while the ${managed ? 'managed ' : ''}CLI starts never sends the prompt`, async () => {
    const f = await fixture({ attach: 'hold' });
    try {
      const mcpServers = { faifocode_agents: { env: {} } };
      f.start('hang', managed ? { managedTransportEpoch: 'epoch', mcpServers } : {});
      await f.until(message => message.method === 'cli/attach');
      // A managed turn answers only once the CLI is up, so the daemon still keeps the Stop.
      if (managed) f.giveUpStart(); else f.stop();
      f.reply(f.held[0], true);
      await f.completed(1);
      assert.equal(f.events('turn.started').length, 1);
      assert.equal(f.events('turn.completed')[0].status, 'interrupted');
      assert.equal(f.requests('cli/terminate').length, 1);
      assert.equal((await f.noted()).some(entry => entry.event === 'prompt'), false);
      assert.equal(f.events('runtime.error').length, 0);
    } finally { await f.close(); }
  });
}

test('a Stop with a live background task only interrupts and leaves the job alone', async () => {
  const f = await fixture();
  try {
    f.start('background');
    await f.until(message => message.params?.type === 'tasks.changed');
    f.stop();
    await f.completed(1);
    assert.equal(f.events('turn.completed')[0].status, 'interrupted');
    assert.equal(f.requests('cli/terminate').length, 0);
    assert.equal(f.requests('cli/release').length, 0, 'the query and its task stay');
    assert.equal((await f.noted()).some(entry => entry.event === 'aborted'), false);
  } finally { await f.close(); }
});

test('without the engine asking for it, the sidecar leaves the CLI to the SDK', async () => {
  const f = await fixture();
  try {
    f.start('hang', { cliProcessTree: undefined });
    await f.running('hang');
    f.stop();
    await f.completed(1);
    assert.equal(f.events('turn.completed')[0].status, 'interrupted');
    assert.equal(f.messages.some(message => message.method?.startsWith('cli/')), false);
  } finally { await f.close(); }
});
