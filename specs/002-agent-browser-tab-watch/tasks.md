# Tasks: Watch the agent's browser in tabs

Each group is one Team task and one PR. See the [plan](plan.md) and the
[contract](contracts/browser-tab-view.md). Keep IDs stable. Team records progress.

## A. Browser worker reports pages, frames and Stop
<!-- team id=A lane="Developer 1" depends_on=- -->

- [ ] T001 [US2] Stop a browser call without a later press.
  Covers: FR-005/AS-007, FR-005/AS-008
  Accept: A click that waits for its button when Stop arrives ends with TURN_STOPPED at once, and the page records no press in 50 runs. A press already begun gets its release.
  Accept: A batch stops at the step in progress. Navigation and waits answer at once. After the state is running again, calls on the same page work.
- [ ] T002 [US3] Connect to the daemon with the browser token at the first browser session.
  Covers: FR-006/AS-011
  Accept: Without a token the worker opens no connection and its results are unchanged. With a daemon that is missing, refuses or disappears, every browser call still succeeds.
  Accept: The link reconnects with a growing delay and sends its full state. The token appears in no log, error or tool result.
- [ ] T003 [US1] Report pages, closing reasons and the agent's actions.
  Covers: FR-002/AS-005, FR-003/AS-003, FR-004/AS-004
  Accept: Popups, navigation, closing, a turn's end and a crash each give the state the contract names. A refused page is marked and sends no frame.
  Accept: An activity carries the action and the point, never a value, key or text, and the agent's call does not wait for it.
- [ ] T004 [US4] Send the screencast of a watched page within the limits.
  Covers: FR-008/AS-012, FR-008/AS-014
  Accept: No screencast runs before a watch or after it ends. A watch on a page at rest gets a picture at once, and the last picture after motion is the page's final state.
  Accept: At most 20 frames a second leave the worker and only the newest waits. An oversized frame is skipped while newer ones follow, and the last is reduced until it fits.
  Verify: Run npm test in apps/browser with new tests against a stand-in daemon socket and local pages. Check that existing tool results and the source digest test still pass.

## B. Daemon passes the tab's channel to its owner
<!-- team id=B lane="Developer 2" depends_on=- -->

- [ ] T005 [US3] Give each conversation's browser worker its own token.
  Covers: FR-006/AS-009, FR-006/AS-011
  Accept: Claude, ACP agents and Codex threads, new, resumed and forked, each get the socket and their own conversation's token. For Codex every variable is its own dotted key, and a test shows that the origin policy variable stays.
  Accept: A browser token can do only what the contract lists, for its own conversation. It ends with its conversation or generation, and it is not accepted as an agent token or the reverse.
- [ ] T006 [US1] Route page state and watches between worker and desktop.
  Covers: FR-002/AS-002, FR-002/AS-005, FR-004/AS-004
  Accept: Subscribe, watch, next and unwatch follow the contract. When the worker disconnects its pages close with a reason, and when the desktop disconnects its watches end.
  Accept: browser_tab.view/1 is listed only for owner connections. Titles are cleaned again and counts are bounded.
- [ ] T007 [US4] Pace frames for each watching connection.
  Covers: FR-008/AS-012, FR-008/AS-013
  Accept: The last watch that ends stops the worker's screencast. Two watchers with different speeds each get newer frames, and a third gets limit_reached.
  Accept: A client that stops asking holds one frame in the daemon and is never dropped for it. Its transcript events and answers still arrive.
- [ ] T008 [US3] Refuse every other route and record nothing.
  Covers: FR-006/AS-009, FR-007/AS-010
  Accept: Agent, browser, Control v2 and peer connections get forbidden for every browser_tab operation of the desktop.
  Accept: A marker in a title, an address and a frame appears neither in the journal nor in the log, also after an error and an oversized message.
- [ ] T009 [US2] Tell the worker when a turn is stopped and when the next one starts.
  Covers: FR-005/AS-007, FR-005/AS-008
  Accept: Every accepted session.interrupt sends stopped, also while the turn is starting. The next turn sends running before the provider gets it, for Claude, ACP and Codex.
  Verify: Run the local IPC, terminal, agent token, Codex adapter, ACP, Claude adapter and browser provider tests with new BrowserTabHost tests and fake providers. Build the daemon.

## C. A tab for each page in the desktop
<!-- team id=C lane="Developer 3" depends_on=- -->

- [ ] T010 [US1] Draw a live page in its tab.
  Covers: FR-002/AS-002, FR-002/AS-005
  Accept: The picture is scaled to fit and keeps its proportions at every pane width, zoom step and screen density. The next frame is asked for after painting. A hidden tab ends its watch.
  Accept: Waiting, live, over and refused look as in the approved mock, with nothing but the picture in the tab, in light, dark and follow system, switched live. A late frame of another page or conversation is never shown.
- [ ] T011 [US1] Draw the agent's own pointer and name the tab.
  Covers: FR-003/AS-003, FR-004/AS-004
  Accept: The pointer of the approved mock, in Faifo Design's accent, lands on the point of the picture that the agent used, also when scaled. The provider's name and the action are text that assistive technology can read, and reduced motion is respected.
  Accept: The tab has the page's title as plain text, shortened when long. Its tooltip has the whole title, and the address on a line of its own.
- [ ] T012 [US1] Decide when a tab appears, and add Show Browser.
  Covers: FR-001/AS-001, FR-001/AS-006
  Accept: A new page adds its tab without changing the focus, the current tab or a hidden pane. After the user closes the last one, none appears by itself for that turn.
  Accept: Show Browser on the transcript's browser row opens a tab for every open page with the one used last in front, also with a hidden pane, and works with the keyboard.
- [ ] T013 [US1] Keep the tabs right as pages and conversations change.
  Covers: FR-002/AS-005, FR-004/AS-004
  Accept: When a page is over, the tab in front keeps the last picture and the reason, the tabs of other such pages go, and the next page takes the place of the one that stayed.
  Accept: Only the pages of the selected conversation have tabs. After going to another conversation and back, the same tab is in front, and files, terminals, Report and Changes keep their tabs.
- [ ] T014 [US3] Leave windows and daemons without the feature as they are.
  Covers: FR-006/AS-011
  Accept: A machine window, a relay connection and an older daemon show no tab for a page and no Show Browser, and the desktop sends no browser_tab request to them.
  Verify: Run the new page tab and client tests with a stand-in daemon, the detail pane, transcript, daemon client and machine window tests, and captures in light and dark at two widths and 125% zoom beside the mock. Build the desktop.

## D. The whole path, measured and documented
<!-- team id=D lane="Developer 2" depends_on=A,B,C -->

- [ ] T015 [US1] Prove the path from a page to a real window.
  Covers: FR-001/AS-001, FR-002/AS-002, FR-003/AS-003, FR-004/AS-004, FR-002/AS-005, FR-001/AS-006
  Accept: One test starts the daemon, a fake provider with the real worker, a local page and a window, and checks AS-001 to AS-006. It needs no provider quota and leaves no browser process or profile behind.
- [ ] T016 [US4] Measure the path and set the limits.
  Covers: FR-009/AS-015, FR-008/AS-013
  Accept: A repeatable benchmark, not part of the default suite, reports p50 and p95 from page change to painted frame, and the CPU of daemon, desktop and browser at rest, scrolling and animating.
  Accept: Each limit in the contract and the decision record is confirmed or changed with its number. A result that makes the tab unusable goes to the owner before the step is promoted.
- [ ] T017 [US3] Check privacy and platforms, and update the documents.
  Covers: FR-007/AS-010, FR-006/AS-009
  Accept: The marker search of the specification passes on the whole path. macOS, Windows and Linux run with installed Chrome and with Chrome for Testing, and a combination that was not run is named.
  Accept: Project status, daemon architecture, the browser README, the testing map and the decision records describe what is built.
  Verify: Run the end-to-end test on macOS, Windows and Linux, the benchmark once on each, npm test in apps/browser, both hygiene tests and git diff --check.
