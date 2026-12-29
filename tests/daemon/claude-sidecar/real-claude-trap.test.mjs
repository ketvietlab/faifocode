// Runs the other sidecar tests with the pair variables naming a trap, the way an agent's shell
// names the installed Claude. A test that lets the sidecar load that pair is missing
// `no-real-claude.mjs`. No network, account or quota.
import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, mkdir, copyFile, readFile, readdir, writeFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const sidecar = path.join(here, '../../../apps/daemon/providers/claude-sidecar');

async function trap(t) {
  const dir = await mkdtemp(path.join(tmpdir(), 'kp-claude-trap-'));
  t.after(() => rm(dir, { recursive: true, force: true }));
  const marker = path.join(dir, 'loaded');
  const sdk = path.join(dir, 'node_modules/@anthropic-ai/claude-agent-sdk');
  await mkdir(sdk, { recursive: true });
  await writeFile(path.join(sdk, 'package.json'),
    JSON.stringify({ type: 'module', exports: { '.': { default: './index.mjs' } } }));
  await writeFile(path.join(sdk, 'index.mjs'), `
    import { appendFileSync } from 'node:fs';
    appendFileSync(${JSON.stringify(marker)}, process.argv[1] + '\\n');
    export function query() { throw new Error('the trap pair was loaded'); }
  `);
  const env = { ...process.env, FAIFOCODE_CLAUDE_PAIR: dir,
    FAIFOCODE_CLAUDE_EXECUTABLE: path.join(dir, 'claude') };
  // Set by the outer runner; a nested `node --test` must not report to it.
  delete env.NODE_TEST_CONTEXT;
  const loaded = () => readFile(marker, 'utf8').catch(() => '');
  return { dir, env, loaded };
}

function run(t, args, env) {
  const child = spawn(process.execPath, args, { env, stdio: ['pipe', 'ignore', 'ignore'] });
  t.after(() => child.kill());
  child.stdin.end();
  return new Promise((resolve, reject) => child.on('error', reject).on('close', resolve));
}

test('the trap springs when the sidecar is given the pair', async t => {
  const { dir, env, loaded } = await trap(t);
  const copy = path.join(dir, 'sidecar');
  await mkdir(copy);
  for (const name of await readdir(sidecar))
    if (name.endsWith('.mjs')) await copyFile(path.join(sidecar, name), path.join(copy, name));
  // The sidecar loads its SDK on the first request and exits when its input ends.
  const child = spawn(process.execPath, [path.join(copy, 'index.mjs')],
    { env, stdio: ['pipe', 'ignore', 'ignore'] });
  t.after(() => child.kill());
  child.stdin.write(JSON.stringify({ id: 1, method: 'model/list', params: {} }) + '\n');
  for (let i = 0; i < 500 && !await loaded(); i++)
    await new Promise(resolve => setTimeout(resolve, 20));
  assert.notEqual(await loaded(), '');
});

test('no sidecar test loads the pair its parent names', { timeout: 240000 }, async t => {
  const { env, loaded } = await trap(t);
  const files = [];
  for (const folder of [here, path.join(sidecar, 'test')])
    for (const name of await readdir(folder))
      if (name.endsWith('.test.mjs') && name !== path.basename(fileURLToPath(import.meta.url)))
        files.push(path.join(folder, name));
  // Only the marker counts here: the suite itself reports each test's own result.
  await run(t, ['--test', '--test-concurrency=2', ...files], env);
  assert.equal(await loaded(), '', 'a test ran the trap pair; import no-real-claude.mjs in it');
});
