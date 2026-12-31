# Controlled design parity fixtures

`site.mjs` serves both sides of each HTML pair on loopback. The fixture has six
generic row boxes and six repeated actions. Use `fixturePath` to select the
case, side and state. `expected.mjs` supplies independently authored coordinates,
parents, identities, measured causes, residuals and matrix keys. The 1 px
translation remains within the default comparator tolerance. Comparing it
with zero tolerance exposes the measured shift.

`validate-v1.mjs` exports `assertProjectionV1(projection, { ariaText })` for
the collector and matcher tests. It returns on success and throws an assertion
on invalid input. Pass the separately stored required ARIA text when testing
the encoded private budget. Parent references are snapshot-local. Repeated or
conflicting authored IDs pass shape validation and remain input to matching.
Use the independent fixture expectations to check DOM order, nearest ancestry
and coverage that cannot be inferred from a private projection alone.

`projections.mjs` supplies hand-authored `PROJECTION_CASES` and
`INVALID_PROJECTIONS`. Each positive input pair has an expected set of
reference and candidate local ID pairs and an overall disposition. Some cases
also specify unresolved IDs, moved keys or finding tuples of canonical key,
aspect and disposition. Negative shape examples are edits to the clean
reference. Incomplete evidence is a valid projection and produces an
unverified outcome when no higher-priority mismatch applies.

The replay manifest includes the eight desktop and mobile state/theme cells,
the two widths around the responsive breakpoint, long labels, changed data
and an intentionally uncaptured cell. Its key includes the case, revisions,
state and environment. Replay consumers should associate evidence with the
exact key. `capture: false` describes the deliberately missing evidence.

## Pinned legacy control

From `apps/browser`, use `npm ci`, `npm run install:browser -- --only-shell`,
then run the focused tests. Use the same `PLAYWRIGHT_BROWSERS_PATH` for install
and replay if you set one.

```sh
FAIFOCODE_BROWSER_ENGINE=playwright FAIFOCODE_BROWSER_DOWNLOAD=0 \
  node --test test/parity-fixtures.test.mjs test/parity-legacy.test.mjs \
    test/comparator-limits.test.mjs test/browser-service.test.mjs
```

The reference run used Node 24.14.1 and Playwright 1.63.0's Chromium headless
shell revision 1243, version 153.0.8010.12. The inset yielded seven geometry
findings. The gap yielded five row offsets plus one container extent finding
and an independent color finding. At 390 and 479 px, mobile overflow yielded
seven geometry and seven clipping findings. At 480 and 800 px the comparison
passed without either finding kind.

Reordering rows and swapping two action IDs each changed zero pixels. Both
policies reported two geometry findings for each case. Removing the row and
action IDs also changed zero pixels. The default policy passed with six
order-based pairs at 0.5 confidence. Disabling repeated-group pairing failed
with six missing and six extra findings. The fixture and legacy tests assert
these results separately from the authored parity expectations.
