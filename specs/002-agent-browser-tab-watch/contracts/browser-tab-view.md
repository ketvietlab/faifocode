# Contract: browser_tab.view/1

Two local connections meet in the daemon: the browser worker's and the desktop's.
Envelope, framing and errors are those of the [daemon protocol](../../../docs/daemon-architecture.md).
Field names below are exact. A receiver ignores unknown fields.

## Worker connection

The daemon adds two variables to the worker's environment:
`FAIFOCODE_BROWSER_TAB_SOCKET` and `FAIFOCODE_BROWSER_TAB_TOKEN`. The token is
random and belongs to one conversation and its generation. It is not the agent
token. With either variable missing the worker behaves as today.

The worker connects at its first browser session. `daemon.hello` carries
`{"browser_token": "..."}` and is answered with
`{"ok": true, "browser": true, "protocol_version": 1}`, where the version is the
daemon's current one. Any other operation than those below is `forbidden`. A lost
connection never fails a browser call. The worker connects again with a growing
delay and sends its full state.

Worker to daemon:

| Type | Payload |
| --- | --- |
| `browser_tab.worker.state` | `active_page_id`, `pages` and `closed`. The full list each time, so a lost message repairs itself |
| `browser_tab.worker.activity` | `page_id`, `action`, `x`, `y`. The point is in CSS pixels of the viewport and absent when an action has none |
| `browser_tab.worker.frame` | `page_id`, `frame`, `width`, `height`, `format`, `data` |

- `pages` is in the order they were opened. `active_page_id` is the one that the
  agent used last.
- A page is `page_id`, `title`, `origin`, `address`, `width`, `height` and
  `state`, which is `open` or `refused`. A page that the origin policy refuses is
  `refused` and sends no frames.
- A closed page is `page_id` and `reason`: `closed`, `turn_ended`,
  `browser_exited` or `crashed`.
- `title` is plain text of at most 256 characters without control characters or
  bidirectional overrides. The daemon enforces this again.
- `action` is one of `click`, `type`, `press`, `hover`, `select`, `scroll` or
  `navigate`. The value, the key and the text are never sent.
- `frame` grows by one with each picture of a page. `format` is `jpeg`. `data` is
  base64 of at most 512 KiB of image.

Daemon to worker:

| Type | Payload |
| --- | --- |
| `browser_tab.worker.watch` | `page_id`. Start the screencast and send a picture at once |
| `browser_tab.worker.next` | `page_id`, `frame`. That frame was taken; send a newer one when there is one |
| `browser_tab.worker.unwatch` | `page_id`. Stop the screencast |
| `browser_tab.worker.turn` | `state`: `running` or `stopped` |

While the state is `stopped`, a call in progress ends with `TURN_STOPPED`, a new
one fails with it, and no new press starts. A key or button that is down is
released. The call answers at once, and the page's queue stays held until the
operation has really ended. Closing pages and sessions still works. The daemon
sends `running` before it starts the next turn. A worker without a connection
counts as `running`.

## Desktop connection

`daemon.hello` lists `browser_tab.view/1` in `features`, never in `capabilities`,
for owner connections that authenticated with the local token, under the same
conditions as `pty/1` (protocol minor 1 or later). Every other route answers
`forbidden`.

| Request | Payload | Answer |
| --- | --- | --- |
| `browser_tab.subscribe` | None | `conversations` |
| `browser_tab.watch` | `session_id`, `page_id` | `watch_id`, or `not_found` or `limit_reached` |
| `browser_tab.next` | `watch_id`, `frame` | None |
| `browser_tab.unwatch` | `watch_id` | None |

- `conversations` holds the state of every conversation that has pages, each
  element the same as the payload of `browser_tab.pages`. It is empty when none
  has.
- `not_found` and `limit_reached` are error codes of a failed answer, as are the
  other errors of the protocol. `next` and `unwatch` of an unknown watch answer
  `not_found`.

| Event | Payload | Sent to |
| --- | --- | --- |
| `browser_tab.pages` | `session_id`, `active_page_id`, `pages`, `closed` | Subscribed connections |
| `browser_tab.activity` | `watch_id`, `page_id`, `action`, `x`, `y` | Connections that watch the page |
| `browser_tab.frame` | `watch_id`, `page_id`, `frame`, `width`, `height`, `format`, `data` | One watching connection |
| `browser_tab.watch_ended` | `watch_id`, `reason` | That connection |

- Stop is the conversation's own `session.interrupt`. There is no operation for it here.
- The desktop watches only the page whose tab is visible.
- These requests are not queued while the desktop is disconnected. After a
  reconnect it subscribes and watches again.
- A connection asks for the next frame after it has painted the last one. The
  daemon asks the worker as soon as one watcher is ready.
- The daemon keeps the newest frame of a watched page in memory until the last
  watch ends. It keeps nothing else and writes none of it anywhere.

## Limits

| What | Limit |
| --- | --- |
| Frames for a watched page | 20 a second |
| Image in a frame | 512 KiB |
| Frames sent and not yet asked past | 1 for each watch |
| Watches for a page | 2 |
| Pages in a state message | 64 |

They are provisional until T016 has measured them.
