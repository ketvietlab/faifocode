# Implementation Plan: Watch the agent's browser in tabs

**Feature** 002-agent-browser-tab-watch | [Specification](spec.md) | [Decision](../../docs/decisions/2026-12-28-agent-browser-tab.md)

## Summary

The browser worker keeps running where it runs today, under the provider. It
gains a connection to the daemon and sends pictures of the page while someone
watches. The daemon passes them to the one desktop connection that asked. The
desktop draws them, with one detail tab for each page. The [contract](contracts/browser-tab-view.md)
is fixed in this PR, so its three sides are built at the same time.

## Technical Context

- Worker: Node, `apps/browser`, with `playwright-core` and Chromium's screencast.
  New modules for the daemon link, the screencast and Stop.
- Daemon: C++ and Qt Core, `apps/daemon`. A new `BrowserTabHost` beside
  `TerminalHost`, a browser token beside the agent token, and launch changes for
  Claude, ACP agents and Codex.
- Desktop: `modules/remote` for the client, `apps/desktop` for the tab, Két kit
  widgets and `faifo::Tokens`. No new use of `ThemePalette` or the compatibility
  stylesheet, and no change in `core/`.
- What was checked beforehand is in [findings](research.md).
- No new dependency, no debugging port, and the browser's sandbox and temporary
  profile stay as they are.

## Constitution Check

Checked the [constitution](../../.specify/memory/constitution.md) before and
after design. The owner approves scope with this PR (principle 1). Each
requirement has scenarios and a test without provider quota (2). Tasks use the
existing Team tools (3) and keep their IDs (4). Each PR brings its own evidence,
and no private detail enters the repository (5). No exceptions proposed.

## Project Structure

| PR | Lane | Depends on | Deliverable |
| --- | --- | --- | --- |
| A | Developer 1 | None | Worker link, page state, screencast and Stop in `apps/browser` |
| B | Developer 2 | None | Browser token, launch, `BrowserTabHost` and Stop relay in `apps/daemon` |
| C | Developer 3 | None | Client in `modules/remote`, a tab for each page, the agent's pointer and Show Browser in the desktop |
| D | Developer 2 | A, B and C | End-to-end test, privacy search, measurements, platforms and documentation |

A, B and C run at the same time, each against the contract and a stand-in for the
other side. They can merge in any order, because the desktop shows no tab until
the daemon offers `browser_tab.view/1` and a worker reports a page. A change to
the contract goes to the leader first and reaches all three owners. D joins the
parts.

## Quality gates

1. The decision record is accepted for step 1 before this PR merges.
2. The [Qt mock](../../mockups/qt/README.md#review-and-worktree-flows) shows the
   tabs in light and dark, with a narrow pane and at 125% zoom: live, waiting for
   the first picture, two pages, over with a reason, refused by the origin
   policy, and a tab that comes behind the current one or a hidden pane. The owner
   has approved it. C builds what it shows.
3. Each PR runs the tests of its Verify line and builds what it affects. A and B
   touch who may connect and what is recorded, so they get an independent review.
   C and D follow the team's review policy.
4. The leader runs the full suite once on integration when every task is done.

## Risks

| Risk | What we do |
| --- | --- |
| Playwright presses after Stop, because the wait and the press are one call | Separate them with `trial` and prove it with AS-007 first. If it does not hold, A reports it before building on it |
| Frames delay transcript events on the same connection | Ask for the connection's room before each frame, as terminal output does, and test it with a slow client |
| The Codex environment merge changes in a later version | A test pins the dotted keys. Without a token the worker still works, only without the tab |
| A pane that opens by itself disturbs the user | It never takes the focus, and hiding or closing it is respected. The mock is the place to change this |
| A page passes itself off as another one by its title | The address is on its own line in the tooltip, and nothing is typed into the page in this step. Step 3 needs the address in sight |
| Text looks soft on high-density screens | Measured and shown in D. A sharper still picture is a separate decision |

## Out of scope

Input to the page, keeping pages after the turn, sign-in hand-over, machine
windows, the phone, downloads, and any change to the origin policy or its
settings.
