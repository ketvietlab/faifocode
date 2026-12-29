# Findings

Read on integration at c27b6f913, 2026-12-29.

## Codex and the token (settled)

The decision record asks whether a thread's configuration can add the token to
the process-wide browser server. It can. Checked with codex-cli 0.180.0 in an
empty `CODEX_HOME`, with a stand-in MCP server and `thread/start` only, so no
model was called:

| Thread `config` | Environment the server got |
| --- | --- |
| `mcp_servers.faifocode_browser.env.NAME` | The process-level values and the thread's own |
| `mcp_servers.faifocode_browser.env` as an object | Only the thread's own; the origin policy variable was lost |
| None | The process-level values |

Each thread started its own server process. So use one dotted key for each
variable, never the object. A test must pin this, because losing
`FAIFOCODE_BROWSER_ALLOWED_ORIGINS` would change the origin policy.

## Daemon

- `LocalIpcServer` allows agent connections only `agents.*` and managed task
  operations. A browser token needs its own kind of connection, because it may
  do neither.
- Frames follow the terminal's pattern (`TerminalHost`): signals to one
  connection, and the room of that connection is asked before sending.
- A frame of 512 KiB is about 683 KiB in base64, below the 1 MiB frame limit. A
  client with more than 2 MiB queued is dropped, so frames must wait well before.
- The agent socket value is `QLocalServer::fullServerName()`, a path on macOS
  and Linux and a pipe name on Windows. Node's `net.connect` takes both.
- Messages are a 4-byte big-endian length and compact JSON.

## Worker

- `playwright-core` 1.63 gives a CDP session for each page, as
  `page-diagnostics.mjs` already uses. The screencast is Chromium's
  `Page.startScreencast`, acknowledged frame by frame, so delaying the
  acknowledgement limits the rate.
- Playwright waits up to the action's timeout until a node can be clicked, and
  then presses. A Stop during that wait must not be followed by the press. Its
  `trial` option does the wait without the press, so the worker can look at Stop
  between the two. The implementation must show this with AS-007.
- Claude ends its worker with each query. Codex and ACP agents keep it, so Stop
  must be lifted when the next turn starts.

## Desktop

- `ensureAgentDetailTabs` shows a hidden pane again. The tab that appears by
  itself needs a way in that does not.
- Report and Changes follow the selected conversation in one tab each. Files and
  terminals have a tab each in the same `QTabWidget`, which belongs to the window.
  Pages need both: a tab each, and only those of the selected conversation.

## File sizes

`browser-service.mjs` (1185 lines), `MainWindowAgent.cpp` (1162) and
`SessionHost.cpp` (3794) are over the limit in AGENTS.md, and
`LocalIpcServer.cpp` is close to it. New behavior goes into new files, and these
get only the calls.
