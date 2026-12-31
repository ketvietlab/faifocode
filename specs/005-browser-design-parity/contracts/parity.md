# Design parity v1

## Invocation

Advertise designParity version 1 through capabilities. Keep the tool count.
Only standalone browser_observe accepts parity: true. Require includeScreenshot:
true. Allow label, rootSelector, excludeSelector, detail omitted or summary,
and visibleOnly omitted or false. Reject full, view, visibleOnly true,
maxNodes, maxAriaChars and nested parity with invalid parameters. Validate
selectors as usual. Count roots in the collecting call before excluding
descendants. Default to body. Zero roots give OBSERVATION_ROOT_NOT_FOUND,
multiple roots give PARITY_ROOT_AMBIGUOUS. An excluded root gives
PARITY_ROOT_EXCLUDED. Fail before publishing a snapshot or capture. The
matrix records these failed reads as unverified. Ordinary reads keep their
multi-root behavior.

Return the usual summary and a small parity coverage descriptor. Keep its
150-node and 6000-character ARIA presentation limits and existing truncation
flags. Maintain separate private parity evidence for up to 1000 records
total, including generic owners. Each eligible semantic element contributes
one combined record even beyond the first 150. Only the public prefix gets
action handles. Feed the private semantic descriptors to parity comparison,
never the sliced summary. Compare the existing redacted full ARIA evidence
where available. With excludeSelector prune the excluded subtree including
its contribution to ancestor text and names, retain no ARIA snapshot and
explicitly omit ARIA from the claim on both sides. Exclusion does not mask
screenshot pixels. Missing required ARIA otherwise makes coverage incomplete.
Summary clipping alone cannot make private evidence incomplete. A cut in
the private evidence always prevents a match.

Observe each side after the same scripted state
transition with matching data, locale, theme, scale, viewport and installed
fonts. Use deterministic local fixtures and wait for fonts and layout to settle.
State labels are caller assertions. Never infer a permission or successful
interaction from an image.

Add an optional parity object to visual_compare. Use the existing reference
and candidate snapshot/capture pairs. Require image: false, omit detail and
custom legacy policy in this mode. Accept maxBytes under existing view limits
(default 8192). An example caller contract follows.

```json
{
  "parity": {
    "version": 1,
    "screen": "contacts",
    "referenceRevision": "fixture-v1",
    "candidateRevision": "fixture-v2",
    "state": "populated",
    "rules": [
      {"key":"customer-name","aspect":"text","expect":"variable"},
      {"key":"tax","aspect":"presence","expect":"optional-extra"}
    ]
  },
  "image": false,
  "maxBytes": 8192
}
```

Require all labels above, each 1–64 safe ASCII identifier characters.
Allow zero to 64 unique key/aspect rules. Reject duplicates, unknown fields,
wildcards and incompatible combinations. Other choices are presence/required,
presence/review-rule and text/exact. Match exact canonical keys unique across
the scope. No page-supplied rules, executable expressions or file reads.
Only the caller supplies reviewed expectations. Record a digest of canonical
sorted rules and labels. A comparison against an unapproved reference remains
a measurement, never an approval. Do not permit an agent to broaden exceptions
during verification to obtain a pass.

## Evidence

Extend the existing evidence checks. Require the exact capture produced with
each opted-in observation. Reuse session, page, origin, action, revision and
environment checks. Mismatched pairs are errors. Environment mismatch blocks
comparison. Never compare a native PNG as structured evidence. Require the same scope mode and exclusion policy on both sides.
If either side explicitly selects a root or excludes descendants, mark
whole-viewport raster as contextOnly. Preserve raw counts and raw status
even above threshold, but never use those pixels to change the scoped
disposition. A scoped match covers structured evidence only. No scoped
pixel claim is available. For two unscoped, unfiltered reads the normal
viewport raster rule applies.

Collect a bounded light DOM projection within the existing allowed frame and
redaction boundaries. Walk at most 4096 elements to depth 64, retain at most
1000 records and 1 MiB encoded per snapshot. Enforce limits during traversal,
including anonymous wrappers. Mark unsupported embedded surfaces, hidden
coverage gaps, truncation of required evidence or unresolved scope unverified.
Do not read excluded descendants. Use two animation frames for stability,
check fonts, mutations and measured boxes before and after capture under a
two-second added deadline. Mark instability unverified. This samples rendered
state and cannot guarantee atomic capture of animation, canvas or live data.

Each record carries snapshot-local id, explicit layout parent id or null,
ordered children, viewport box in CSS pixels, offsets from parent content box,
padding, border widths, display, direction, writing mode, gap, alignment,
overflow, scroll and clipping evidence. Include visible generic row boxes,
layout owners and declared component boundaries even when absent from semantic
output. Link existing semantic records by element identity in the same read,
never by traversal index. Keep parent relations acyclic. Skip boxless wrappers
in layout links while retaining declared component ancestry separately.

Optional data-canonical-id identifies an instance. data-design-component and
data-design-variant declare type and variant. Keep nearest declared parent
and link to layout and semantic IDs where available. Use bounded, sanitized
identifiers and existing exclusion rules. Expose local aliases in reports,
never raw attribute values, form values, arbitrary text, URLs or CSS strings.
Report only normalized measurements, changed properties and references.
A declared token or type is a claim. Do not infer token identity from RGB,
framework internals, source locations or class names. Absent instrumentation
limits the claim to observed layout and semantics.

## Shared internal record v1

Group A freezes a test validator and hand-authored examples for B and C
before either starts. Use the same validator on collector output and matcher
input. The following types describe private data, never the public reply.

```text
Projection = {version: 1, records: Record[], coverage: Coverage}
Id = positive integer unique within a snapshot
Box = {x: number, y: number, width: number, height: number}
Edges = {top: number, right: number, bottom: number, left: number}
Record = {
  id: Id, parentId: Id|null, children: Id[], componentParentId: Id|null,
  canonicalId: string|null, testId: string|null, domId: string|null,
  component: string|null, variant: string|null, semantic: Semantic|null,
  layout: Layout|null
}
Semantic = {role: string, name: string, text: string, tag: string,
            clipped: boolean, styles: map<string,string>, publicRef: string|null}
Layout = {box: Box, offset: {x: number, y: number}|null,
          padding: Edges, border: Edges, display: string, direction: string,
          writingMode: string, rowGap: number|null, columnGap: number|null,
          justifyContent: string, alignItems: string, overflowX: string,
          overflowY: string, scrollWidth: number, scrollHeight: number,
          clipped: boolean}
Coverage = {visited: integer, retained: integer, complete: boolean,
            stable: boolean, reasons: Reason[], aria: full|excluded|missing,
            raster: contextOnly|viewport, summaryTruncated: boolean}
Reason = traversalLimit|depthLimit|recordLimit|byteLimit|unsupported|
         missingRequired|fontPending|mutation|geometryChanged|deadline
```

Use finite CSS pixels, viewport box origins and parent-content offsets.
Null means absent or inapplicable, never zero. A boxless declaration has
null layout. Its layout children bypass it. Use null parent and offset at
the layout root. Children list direct layout edges in DOM order. Component
parents point to the nearest declared ancestor. Semantic membership shares
the record ID. Normalize both sides to the same coordinate system before
comparison. Keep strings redacted and limited as in observation. Count
any lossy cut in required fields as missingRequired. A full ARIA string
used for comparison counts toward the private byte cap. On overflow omit
it and flag byteLimit. Record every applicable reason once. Instability
sets stable false and a reason. Complete requires stable, no reasons and
retained equal to records.length. Neither summaryTruncated nor deliberate
ARIA exclusion adds a reason. A missing required dimension does.

## Matching and interpretation

1. Match unique canonical IDs first, then unique test or DOM IDs where no
   stronger identity conflicts. Enforce one-to-one use. Within matched parents
   use unique role/name or unique structural anchors for supporting evidence.
   A changed or duplicate explicit key, conflicting parents or identical repeated
   controls require uncertainty unless other stable evidence resolves the
   conflict. Order alone never establishes identity. Compare ordering within
   matched siblings separately. Report moved keys even at zero pixel difference.
2. Preserve raw comparison counts and finding IDs before legacy result slicing.
   Keep low-confidence legacy pairs separate from authoritative evidence.
   A missing key with a plausible replacement is ambiguous. A demonstrably
   missing required control is a mismatch. Transparent undeclared wrappers
   with equivalent measured composition remain informational.
3. For a common translation, locate the nearest matched boundary with a
   measured inset change explaining the child offsets. For a one-dimensional
   non-wrapping grid or flex stack, require matched order, equal child sizes,
   measured gap change and offsets consistent with index times gap delta.
   Require at least two independent children. Compare unrounded measurements
   within 1 CSS px, report signed deltas. Include explained container extent
   changes. Avoid attributing unexplained movement to padding or gap. Wrapping,
   competing causes, transformed coordinates and insufficient samples retain
   residuals with uncertainty. Never claim an exact CSS declaration or file.
4. Assign each raw finding one primary group or residual. Link related
   findings without double counting. Split mixed-axis deltas into explained
   and residual parts with the same evidence ID. Preserve clipping, independent
   style changes, missing controls and unexplained accessibility differences.
   Keep raw and grouped counts separate. Include raw raster counts, never use
   a pixel percentage alone to clear structural evidence or identify a cause.

## Outcomes and cost

Report independent finding dispositions. Unexplained text or optionality is
uncertain by default. A variable text rule accounts only for that text and
its proven duplicate semantic consequences. An allowed extra is extension.
An observed presence difference with review-rule is rule-difference and needs
human review. No rule excuses overflow, a different required role or unrelated
changes. Exact text, declared variant, required presence, meaningful order,
clipping and measured layout violations are mismatch. Attribute aggregate ARIA
or raster differences to an exception only with supporting evidence, otherwise
retain uncertainty. Only a decision-bearing whole-viewport raster delta above the default
threshold needs review when unexplained.

Return a distinct parity report with raw status and coverage. Overall priority
is mismatch, unverified, uncertain (including rule-difference), extension,
then match. Preserve all flags even when a mismatch wins. No green result
for truncated, blocked or unreliable evidence. A match applies only to the
declared scope, dimensions and checks. Include both evidence IDs, environment,
contract digest, counts by disposition, measured limits and grouped evidence.
Report groups before details, then residuals, ordered by severity and stable
local traversal order. Each group has an ID, basis, expected and actual
measurements, affected count and paged member IDs. Never imply automatic repair.

Page the serialized UTF-8 JSON result including envelope fields and cursor.
Use a bounded header and individual membership records so the minimum budget
can progress. Return a typed budget error if a record cannot fit. Reuse the
same comparison inputs with parity.cursor bound to both evidence pairs,
contract and immutable report. Reject tampering, expiry and changed inputs.
Return exact counts over retained evidence even when paged. Limit retained
parity evidence and reports together to 16 MiB per worker, evict oldest first
and fail closed on eviction. Keep no new handles. Release on evidence removal,
either session closing, Stop and shutdown. Mark all parity results as untrusted
page content through MCP. No automatic image or background recapture.
