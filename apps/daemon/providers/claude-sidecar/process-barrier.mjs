import { execFile, spawn } from 'node:child_process';
import path from 'node:path';

// Uses the SDK's public spawnClaudeCodeProcess hook. An ACK/kill request is not
// proof of closure: only the owned child's actual exit settles this barrier.
export class ProcessBarrier {
  constructor() { this.processes = []; this.closing = false; this.stderr = ''; }
  spawn = options => {
    if (this.closing) throw new Error('mutation_refresh_unavailable: Claude transport already closed.');
    const child = spawn(options.command, options.args, {
      cwd: options.cwd, env: options.env, signal: options.signal,
      stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true,
    });
    child.stderr.on('data', chunk => { this.stderr = (this.stderr + chunk).slice(-4096); });
    const record = { child, exited: false };
    record.done = new Promise(resolve => {
      const exited = () => { record.exited = true; resolve(); };
      child.once('exit', exited);
      child.once('error', () => { if (!child.pid) exited(); });
    });
    this.processes.push(record);
    return child;
  };
  get spawned() { return this.processes.length > 0; }
  async drain(timeoutMs = 5000) {
    this.closing = true;
    const wait = async duration => {
      let timer;
      try {
        return await Promise.race([
          Promise.all(this.processes.map(record => record.done)).then(() => true),
          new Promise(resolve => { timer = setTimeout(() => resolve(false), duration); }),
        ]);
      } finally { clearTimeout(timer); }
    };
    if (await wait(timeoutMs)) return true;
    for (const { child, exited } of this.processes)
      if (!exited) child.kill('SIGKILL');
    return wait(1000);
  }
}

// How long each step of ending a stopped turn may take. `turnMs` is the most a Stop
// takes to end its turn, whatever does not answer.
export const stopLimits = { engineMs: 2000, taskkillMs: 3000, turnMs: 15000, spawnMs: 15000 };

// The sidecar's own requests to FaifoEngine. One that gets no answer in time resolves
// to null, and its late answer is dropped.
export class EngineRequests {
  constructor(write) { this.write = write; this.count = 0; this.waiting = new Map(); }
  request(method, params, timeoutMs) {
    const id = `cli:${++this.count}`;
    return new Promise(resolve => {
      const timer = setTimeout(() => this.settle({ id }), timeoutMs);
      this.waiting.set(id, result => { clearTimeout(timer); resolve(result); });
      this.write({ id, method, params });
    });
  }
  notify(method, params) { this.write({ method, params }); }
  // True when `message` is an answer to one of these requests, late ones included.
  settle(message) {
    if (message.method || typeof message.id !== 'string' || !message.id.startsWith('cli:')) return false;
    const answer = this.waiting.get(message.id);
    this.waiting.delete(message.id);
    answer?.(message.result ?? null);
    return true;
  }
}

export function taskkill(pid, timeoutMs) {
  const program = path.win32.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'taskkill.exe');
  return new Promise(resolve => {
    // A taskkill that cannot be ended must not hold the Stop.
    const timer = setTimeout(resolve, timeoutMs + 500);
    execFile(program, ['/PID', String(pid), '/T', '/F'], { timeout: timeoutMs, windowsHide: true },
      () => { clearTimeout(timer); resolve(); });
  });
}

// The Claude CLI of one query and everything it starts. On Windows FaifoEngine puts the
// CLI in a Job Object as it starts, so a Stop ends what it started even after a shell
// between them has exited. Without that job only taskkill is left, which cannot confirm.
export class CliTree {
  constructor(engine, { kill = taskkill, limits = stopLimits } = {}) {
    this.engine = engine;
    this.kill = kill;
    this.limits = limits;
    this.processes = [];
    this.closed = false;
    this.spawned = new Promise(resolve => { this.settleSpawn = resolve; });
  }
  hook(spawnProcess) {
    return options => {
      if (this.closed) throw new Error('Claude turn stopped.');
      const child = spawnProcess(options);
      if (child.pid) this.processes.push({
        child,
        attached: this.engine.request('cli/attach', { pid: child.pid }, this.limits.engineMs)
          .then(result => result?.attached === true),
      });
      this.settleSpawn();
      return child;
    };
  }
  // Settles once the CLI is in its job, or is known to have none. The prompt waits here.
  async ready() {
    let timer;
    await Promise.race([this.spawned,
      new Promise(resolve => { timer = setTimeout(resolve, this.limits.spawnMs); })]);
    clearTimeout(timer);
    await Promise.all(this.processes.map(entry => entry.attached));
  }
  // Ends the CLI and what it started. True only when FaifoEngine saw the job empty;
  // false means a command may still be running. Nothing can start afterwards.
  async terminate() {
    this.closed = true;
    this.settleSpawn();
    let confirmed = true;
    for (const { child, attached } of this.processes) {
      const covered = await attached;
      const reply = await this.engine.request('cli/terminate', { pid: child.pid }, this.limits.engineMs);
      if (covered && reply?.terminated === true) continue;
      confirmed = false;
      // While Node still holds the child, its PID cannot name another process.
      if (child.exitCode === null && child.signalCode === null)
        await this.kill(child.pid, this.limits.taskkillMs);
    }
    return confirmed;
  }
  // The query is over: FaifoEngine forgets the job; what still runs in it keeps running.
  release() {
    for (const { child } of this.processes) this.engine.notify('cli/release', { pid: child.pid });
    this.processes = [];
  }
}

export async function refreshWithin(operation, timeoutMs = 15000) {
  let timer;
  try {
    return await Promise.race([operation,
      new Promise((_, reject) => {
        timer = setTimeout(() => reject(new Error('mutation_refresh_unavailable: Claude context refresh timed out.')), timeoutMs);
      }),
    ]);
  } finally { clearTimeout(timer); }
}
