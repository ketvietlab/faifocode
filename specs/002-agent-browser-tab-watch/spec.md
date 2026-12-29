# Feature Specification: Watch the agent's browser in tabs

**Feature** 002-agent-browser-tab-watch | **Status** Draft | **Date** 2026-12-29

An agent opens pages with the `faifocode_browser` tools. The user sees
screenshots in the transcript but not the page. This feature is step 1,
Watch, of the [browser tab decision](../../docs/decisions/2026-12-28-agent-browser-tab.md):
a tab beside the conversation for each page, with the live picture and the
agent's own pointer.

## Clarifications

Decided by the owner:

- This round covers step 1 only.
- A page is a tab, and the user opens and closes it like any other. The tab holds
  only the picture: no header, no page list and no Stop of its own. Several pages
  are several tabs.
- The agent has its own pointer from the start, in Faifo Design's blue. It never
  looks like the user's.

Approved by the owner with the mock:

- The tab is named by the page's title. Its tooltip has the whole title and, on a
  line of its own, the address. That is enough while nobody types into the page.
  Step 3 must keep the address in sight.
- A tab appears by itself when the agent opens a page. It never takes the focus
  or the current tab, and never opens a pane that the user has hidden.
- After the user closes the last of these tabs, none appears by itself until the
  next turn. Show Browser on the transcript's browser row opens a tab for every
  open page, with the one that the agent used last in front.
- When a page is over, the tab in front stays with the last picture and the
  reason. The tabs of other pages that are over go. The next page takes the place
  of a tab that is over, so they do not pile up from turn to turn.
- Stop is the conversation's.

Proposed, and settled when the owner merges this PR:

- Keeping pages after the turn (step 2), input from the user (step 3) and machine
  windows or the phone (step 4) each need their own round. Nothing here takes
  input for the page.
- The pane has the pages of the selected conversation. Another conversation
  brings its own, and going back finds the same tab in front.
- Every way to stop a turn reaches the browser worker, not only the button.
- Performance is measured in the last deliverable, after the parts have merged
  into integration and before the step is promoted. The limits are set again
  from those results.

## User Scenarios & Testing

### User Story 1 - Follow what the agent does (Priority: P1)

As a user, I want to see the page the agent works on while it works, so that I
notice a wrong turn before the final answer. Test independently with a fake
provider that opens a local page, clicks, types and closes it, and a window
that shows that conversation.

- AS-001 The agent opens a page in the selected conversation. A tab named by the page appears with the live picture. The composer keeps the focus and the current tab stays current.
- AS-002 The page changes while the tab is visible. The tab shows the change. When the page comes to rest, the last picture shown is the page's final state.
- AS-003 The agent clicks or types. The tab draws the agent's pointer at that point, with the provider's name and the action, and never the typed text. A press shows a ring. The pointer differs from the user's in shape, colour and name.
- AS-004 The agent opens a second page. It gets its own tab, and the current tab stays current. Show Browser is offered while the page that the agent used last is not in view, and brings it to the front.
- AS-005 A page closes, the turn ends or the browser exits. The tab in front keeps the last picture, dimmed, with the reason, and the next page takes its place. The tabs of other pages that are over go.
- AS-006 The user has hidden the pane or closed the last of the tabs. A new page does not bring them back during that turn. Show Browser does.

### User Story 2 - Stop what the agent does in the page (Priority: P1)

As a user, I want Stop in the conversation to take effect in the page, so that
the agent does not press one more button after I stopped it. Test independently
with a page whose button becomes clickable only after Stop.

- AS-007 The user presses Stop in the conversation while a click waits for its button. The turn is interrupted, the call ends with TURN_STOPPED and the button never receives the press. A press already begun is completed with its release.
- AS-008 The user sends a new message after Stop. The browser tools work again in the new turn, also for a provider that keeps its worker between turns.

### User Story 3 - Keep the page on this computer (Priority: P1)

As a user, I want nobody else to receive these pictures, because a page can show
private data. Test independently with one connection of each kind against a
daemon that has a watched page.

- AS-009 Agent tokens, browser tokens, Control v2 and peer connections get forbidden for every operation of the tab. A browser token can only report pages and send frames for its own conversation.
- AS-010 After a watched turn, no frame, page title or page address that came through the tab's channel is in the journal, the log, a notification or an upload.
- AS-011 A machine window shows no tab for a page and no Show Browser. A desktop or daemon without the feature, and a worker without a token, behave as before.

### User Story 4 - Pay only for what is watched (Priority: P2)

As a user, I want the tabs to cost nothing when I do not look at it and never to
slow the conversation. Test independently with a page that animates all the
time and a client that draws slowly.

- AS-012 No visible tab watches the page. No screencast runs. When the tab becomes visible, a picture arrives at once.
- AS-013 A client draws slowly while the page animates. It gets fewer and newer frames, no queue grows, and answers and transcript events on the same connection still arrive.
- AS-014 A frame exceeds the size limit. It is skipped while newer ones follow. The last one is sent with lower quality, then smaller, until it fits.
- AS-015 The step's report gives p50 and p95 from a change in the page to the frame painted in Qt, and the CPU of the daemon, the desktop and the browser with a page at rest, scrolling and animating.

### Edge Cases

- A popup opens and closes at once, or a page closes while the user selects its tab.
- The agent opens many pages. The tab strip scrolls and its list names every tab.
- The daemon restarts, or the worker loses its connection, during a watched turn.
- Two windows watch one page and draw at different speeds. A third one asks.
- The page is on an address that the origin policy refuses.
- A title carries control characters or a bidirectional override, or is very long.
- The user switches conversation, theme, zoom or pane width while frames arrive.
- A frame that arrives after its page closed, or for a watch that has ended.

## Requirements

### Functional Requirements

- FR-001 [US1] Show the pages of the selected conversation without taking the focus, respect a hidden pane and closed tabs, and offer Show Browser. Covers AS-001, AS-006.
- FR-002 [US1] Show the live page scaled to fit without resizing it, and keep the last picture with a reason when it ends. Covers AS-002, AS-005.
- FR-003 [US1] Draw the agent's own pointer, unlike the user's, with the provider's name and the action, without the typed text and without delaying the agent. Covers AS-003.
- FR-004 [US1] Give each page its own tab, leave the current one to the user, and bring the page used last to the front on request. Covers AS-004.
- FR-005 [US2] Carry every Stop of a turn into the browser worker and release it with the next turn. Covers AS-007, AS-008.
- FR-006 [US3] Accept the tab's operations only from the owner's local connections and limit a browser token to one conversation. Covers AS-009, AS-011.
- FR-007 [US3] Keep frames, titles and addresses of the tab in memory only. Covers AS-010.
- FR-008 [US4] Capture only while watched, keep only the newest frame and stay within the size and rate limits. Covers AS-012, AS-013, AS-014.
- FR-009 [US4] Measure the whole path and set the limits from the results. Covers AS-015.

## Success Criteria

- SC-001 An end-to-end run with a fake provider and a real Chromium shows each of AS-001 to AS-006 in a real window, without provider quota. FR-001, FR-002, FR-003, FR-004.
- SC-002 In 50 runs of AS-007, the page records no press after Stop and no button stays down. FR-005.
- SC-003 A search for a marker in the page's title, address and content finds nothing in the journal and the log, and each refused connection type gets forbidden. FR-006, FR-007.
- SC-004 With no such tab visible, the worker starts no screencast. With a client that never asks for the next frame, the daemon holds one frame for each watched page. FR-008.
- SC-005 The measurements exist for macOS, Windows and Linux, and each limit is confirmed or changed with the number behind it. FR-009.

See the [plan](plan.md), [contract](contracts/browser-tab-view.md),
[findings](research.md), [requirements checklist](checklists/requirements.md)
and [tasks](tasks.md).
