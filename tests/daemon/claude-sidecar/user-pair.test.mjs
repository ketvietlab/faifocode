// The sidecar with the SDK and Claude Code pair a user installed: the SDK comes from the pair's folder,
// outside the sidecar's own, and runs the pair's executable.
import './no-real-claude.mjs';
import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, mkdir, copyFile, readdir, writeFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';

// Names the SDK it is and the executable it was told to run.
const stubSdk = label => `
  export function query({ options }) {
    return {
      async supportedModels() {
        // The CLI and its shells must not inherit the pair's names.
        const leaked = Object.keys(process.env).filter(name => /^FAIFOCODE_CLAUDE_(PAIR|EXECUTABLE)$/.test(name));
        return [{value: leaked.length ? 'leaked ' + leaked : '${label}', displayName: options.pathToClaudeCodeExecutable || 'sdk default'}];
      },
      close() {},
      async *[Symbol.asyncIterator]() {},
    };
  }
`;

async function installSdk(root, label) {
  const sdk = path.join(root, 'node_modules/@anthropic-ai/claude-agent-sdk');
  await mkdir(sdk, { recursive: true });
  await writeFile(path.join(sdk, 'package.json'),
    JSON.stringify({ type: 'module', exports: { '.': { default: './index.mjs' } } }));
  await writeFile(path.join(sdk, 'index.mjs'), stubSdk(label));
}

async function listedModel(t, withPair) {
  const dir = await mkdtemp(path.join(tmpdir(), 'kp-claude-pair-'));
  t.after(() => rm(dir, { recursive: true, force: true }));
  const sidecar = path.join(dir, 'sidecar');
  const pair = path.join(dir, 'pair with space');
  await mkdir(sidecar);
  const source = fileURLToPath(new URL('../../../apps/daemon/providers/claude-sidecar/', import.meta.url));
  for (const name of await readdir(source))
    if (name.endsWith('.mjs')) await copyFile(path.join(source, name), path.join(sidecar, name));
  await installSdk(sidecar, 'packaged');
  await installSdk(pair, 'user');
  const env = { ...process.env };
  if (withPair) {
    env.FAIFOCODE_CLAUDE_PAIR = pair;
    env.FAIFOCODE_CLAUDE_EXECUTABLE = path.join(pair, 'claude');
  }
  const child = spawn(process.execPath, [path.join(sidecar, 'index.mjs')],
    { env, stdio: ['pipe', 'pipe', 'pipe'] });
  t.after(() => child.kill());
  let stderr = '';
  child.stderr.on('data', b => stderr += b);
  const answer = new Promise((resolve, reject) => {
    createInterface({ input: child.stdout }).on('line', line => {
      const event = JSON.parse(line);
      if (event.id === 1) resolve(event);
    });
    setTimeout(() => reject(new Error('no model list: ' + stderr)), 10000).unref();
  });
  child.stdin.write(JSON.stringify({ id: 1, method: 'model/list', params: {} }) + '\n');
  return { model: (await answer).result.data[0], pair };
}

test('a user-installed pair supplies both the SDK and the executable', async t => {
  const { model, pair } = await listedModel(t, true);
  assert.equal(model.model, 'user');
  assert.equal(model.displayName, path.join(pair, 'claude'));
});

test('without one the sidecar keeps its own SDK and leaves the executable to it', async t => {
  const { model } = await listedModel(t, false);
  assert.equal(model.model, 'packaged');
  assert.equal(model.displayName, 'sdk default');
});
