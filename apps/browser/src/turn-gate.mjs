import { AsyncLocalStorage } from "node:async_hooks";
import { setMaxListeners } from "node:events";
import { BrowserApiError } from "./errors.mjs";

// Stop of a turn. A call keeps the signal of the turn it started in, so it stays stopped even
// after the next turn runs. Playwright takes that signal and gives up its wait, so an action that
// was waiting for its element never presses it afterwards.

const turnStopped = () =>
  new BrowserApiError("TURN_STOPPED", "The turn was stopped; browser calls work again in the next turn");

function newController() {
  const controller = new AbortController();
  // Every call and every Playwright operation under it listens.
  setMaxListeners(0, controller.signal);
  return controller;
}

export class TurnGate {
  constructor(onStop) {
    this.controller = newController();
    this.calls = new AsyncLocalStorage();
    this.onStop = onStop;
  }

  get signal() {
    return this.calls.getStore() ?? this.controller.signal;
  }

  get stopped() {
    return this.signal.aborted;
  }

  setState(state) {
    if (state === "stopped" && !this.controller.signal.aborted) {
      this.controller.abort(turnStopped());
      this.onStop?.();
    } else if (state === "running" && this.controller.signal.aborted) this.controller = newController();
  }

  check() {
    if (this.signal.aborted) throw turnStopped();
  }

  // Answers with TURN_STOPPED as soon as the turn is stopped. The operation itself goes on until
  // it has really ended, and keeps whatever it holds, such as its page's queue, until then.
  run(operation) {
    const { signal } = this.controller;
    if (signal.aborted) return Promise.reject(turnStopped());
    return new Promise((resolve, reject) => {
      const stop = () => reject(turnStopped());
      signal.addEventListener("abort", stop, { once: true });
      this.calls
        .run(signal, async () => operation())
        .then(resolve, reject)
        .finally(() => signal.removeEventListener("abort", stop));
    });
  }
}

// The keys of a chord such as "Control+Shift+a", split as Playwright splits it.
function chordKeys(chord) {
  const keys = [];
  let key = "";
  for (const character of chord) {
    if (character === "+" && key) {
      keys.push(key);
      key = "";
    } else {
      key += character;
    }
  }
  keys.push(key);
  return keys;
}

// Playwright presses the keys of a chord one message at a time, so a Stop can fall between a key
// going down and up. A release of a key that never went down is harmless; a key left down is not.
export async function releaseKeys(keyboard, chord) {
  for (const key of chordKeys(chord).reverse()) await keyboard.up(key).catch(() => {});
}
