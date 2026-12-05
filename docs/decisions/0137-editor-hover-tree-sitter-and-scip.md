# 0137: Editor hover from tree-sitter locals and SCIP indexes

Status: accepted
Date: 2026-12-05

## Context

Resting the mouse on an identifier in the editor shows nothing. Editors usually
answer that from a language server. A server per language and per worktree is
too heavy for how KétPlus is used: one window often holds many worktrees of the
same repository while agents edit them in the background, and `tsserver` or
`clangd` each take hundreds of megabytes to gigabytes per project. ADR 0135
already starts clangd on demand for C/C++ navigation; hover should not make that
the default for every language.

Two cheaper sources together cover most of what a hover is for:

- **tree-sitter** (ADR 0136 chose it for highlighting) parses the open buffer in
  milliseconds and follows unsaved edits. With a `locals.scm` query it can
  resolve a name to its definition in the same file and read what is written
  there: the declaration line, the doc comment above it and any type annotation.
  It cannot infer types or see other files.
- **SCIP** (the `sourcegraph/scip` protobuf schema) is a precomputed index that
  compiler-backed indexers write: for each document, every occurrence with its
  symbol, and for each symbol its documentation and a signature with inferred
  types. It covers imported, cross-file and library symbols, but only as of the
  revision that was indexed. An index for one commit serves every worktree that
  has that commit checked out.

## Decision

Hover looks up a symbol in this order and shows the first answer:

1. tree-sitter locals for a symbol defined in the current buffer;
2. a SCIP index for anything else, or to add inferred types to a local symbol;
3. nothing. No language server is started for hover. A later decision may add one
   on demand, as ADR 0135 did for C/C++ navigation.

TypeScript and JavaScript (with TSX/JSX) go end to end first; Python, Go, C/C++
and Rust follow, each with its grammar, its `locals.scm` and its indexer.

### tree-sitter locals (live, current file)

- The runtime, grammars and queries live in `ketplus-syntax`, as ADR 0136 decided
  for highlighting. This decision adds a locals API beside the highlight API: for
  a byte offset it returns the definition it resolves to (range, kind) and the
  ranges of the declaration's signature, the comments directly above it and its
  type annotation. Both APIs use one incremental parse of the buffer; hover never
  parses again.
- KétPlus writes its own `locals.scm` per language, starting from the grammar
  repositories' MIT queries. Definitions carry a kind
  (`@definition.parameter`, `.variable`, `.function`, `.class`, `.type`,
  `.import`) so the editor can tell a parameter from a local.
- The same resolution gives the `parameter` role of ADR 0136 its meaning: a
  reference that resolves to a parameter definition is styled `parameter`, and
  any other local `variable`, as VS Code colours them. It falls back to
  `variable` in schemes that do not set it.
- A definition whose kind is `import` is not answered locally; the lookup moves
  on to SCIP, because the useful information is in the imported module.
- The hover shows, as written in the buffer: the signature (the declaration up to
  its body, at most a few lines), the doc comment with JSDoc tags rendered as
  Markdown, and nothing else. It never guesses types.
- When ADR 0136's fallback applies (no grammar, file above the size limit,
  parse over budget) there is no locals answer and the lookup goes to SCIP.

### SCIP indexes (precomputed, cross-file)

- **Reader.** `core/` gets a small SCIP reader that decodes the protobuf wire
  format for the fields hover needs (`Index.metadata`, `documents`,
  `external_symbols`; `Document.relative_path`, `occurrences`, `symbols`,
  `position_encoding`; `Occurrence.range`, `symbol`, `symbol_roles`,
  `override_documentation`; `SymbolInformation.symbol`, `documentation`,
  `signature_documentation`, `display_name`, `kind`). It skips unknown fields.
  No protobuf library or generated code is linked. The reader maps the file,
  reads the document table and a symbol-to-document map once, and decodes a
  document's occurrences only when a hover needs them, keeping a few in a small
  LRU. Reading is bounded: a size cap per index, a nesting limit, and a length
  check on every field, and a malformed index is rejected, never trusted.
- **Lookup.** The cursor's UTF-16 position (or UTF-8, as the document declares)
  finds the narrowest occurrence in the current document; its symbol finds the
  `SymbolInformation` in that document, in the document that defines it, or in
  `external_symbols`. The hover shows `signature_documentation` as a code block
  and `documentation` as Markdown. Local SCIP symbols (`local N`) are used only
  when tree-sitter gave no answer.
- **Generation.** External indexers write the index; KétPlus starts them and
  never bundles them. `scip-typescript` runs with the TypeScript it pins (the 6.x
  line, since TypeScript 7.0 has no programmatic API until 7.1), independent of
  the project's own compiler. Later: `scip-python`, `scip-go`, `scip-clang` (with
  the compilation database ADR 0135 already finds) and `rust-analyzer scip`.
  `core/` finds an indexer itself, as it finds clangd and mmdc: an environment
  variable naming it (`KETPLUS_SCIP_TYPESCRIPT`), then `PATH` and the usual
  global npm locations. An npm package is started as `node` plus the package's
  own script, resolved through its bin link or its Windows npm shim, so a shim is
  never run through `cmd.exe`. KétPlus does not install indexers; without one, a
  hover offers no indexing link.
- **Storage.** Indexes live in the per-user cache directory, never in the
  repository or a worktree:
  `<cache>/code-index/<repository id>/<commit>/<project>/<language>.scip` with a
  `manifest.json` beside it (indexer name and version, project root relative to
  the repository, commit, start and end time, and the Git blob id of every
  indexed file). The project is the nearest directory with a `tsconfig.json`,
  `jsconfig.json` or `package.json`. Files that differed from the commit when
  they were indexed are copied to `sources/<blob id>`, so their indexed text
  stays available for the line diff; committed files are read from Git. A file
  that changed while the indexer ran is left out of the manifest, and its
  positions are not used. The repository id is derived from the Git common directory, so
  all worktrees of one clone share one store. A run writes into a temporary directory
  that is renamed in place, so readers never see a partial index.
- **Sharing and reuse.** A worktree uses the index of its `HEAD` commit. If there
  is none, it uses the index of the nearest ancestor that has one (searched a
  bounded number of commits back) until its own is ready. Worktrees on the same
  commit therefore index it once.
- **Changed files.** Each hover compares the current file's content with the
  blob id the manifest recorded. If they differ, positions are carried from the
  indexed revision to the buffer by a line diff against the indexed blob, and an
  occurrence is used only on a line the diff found unchanged. The hover is marked stale ("indexed at <short commit>; the file
  changed since") when the current file or the file that defines the symbol
  changed. For indexers that can index a subset (packages for `scip-go`,
  translation units for `scip-clang`), the index of a commit can be a base index
  plus a delta index of the changed units, looked up delta first; documents in
  the delta replace the base documents with the same path. Whole-project
  indexers (`scip-typescript`, `rust-analyzer`) re-index the project.
- **When it runs.** Lite runs an indexer only on request (a command, and a link
  in a hover that found nothing). Pro also schedules it in the background: after
  a commit in a worktree it watches and after a branch switch, debounced, and
  never while the index for that commit exists or is being written.

### Resource limits

- One indexer process at a time for the whole app, queued per project; a request
  for a project that is already queued or running is ignored.
- Indexers run at lower priority (`nice` on macOS and Linux, below-normal
  priority on Windows), with a wall-clock limit (10 minutes by default) after
  which they are stopped. The Pro scheduler records a stopped run so it does not
  retry the same commit by itself. Node-based indexers get a heap limit (`--max-old-space-size`,
  2 GB by default). Background indexing pauses on battery power.
- Pro background indexing does not start while the machine is above a load
  threshold or an agent turn in that worktree is running.
- The store has a size limit (1 GB by default) and keeps the index of every
  worktree's `HEAD` first, then the most recently used. Older commits are removed.
- A loaded index is released after 10 minutes without a hover in its repository.
- tree-sitter work stays within ADR 0136's size limit and time budget. A hover
  request on the UI thread never waits for a parse; it answers from the last
  finished tree, or not at all.

### Measurement

Each source is measured once it is implemented, before it is enabled by
default, and the numbers go into the pull request that enables it and into
`docs/project-status.md`. The limits above are starting values that these
measurements confirm or change. Runs use a release build on the macOS build
machine, with fixtures of a small, a medium and a large TypeScript project (the
largest at least 1,000 files, plus a single file above 1 MB and a minified file).

- **tree-sitter locals:** first parse and incremental reparse time per file size;
  locals query and hover lookup time (median and 95th percentile); added resident
  memory per open buffer and for 20 open buffers; time spent on the UI thread
  while typing quickly in a large file.
- **SCIP:** index file size per project; time to open an index and build the
  symbol map; resident memory of a loaded index, and after hovering across many
  documents; hover lookup time, with and without the line-diff mapping for a
  changed file; memory returned after the idle release.
- **Indexers:** wall time, peak resident memory and CPU time of each indexer per
  fixture, through the same runner and limits the app uses; and the app's own
  memory and UI responsiveness while one runs.
- **Many worktrees:** 10 worktrees of one repository open in one window, on one
  commit and on 10 different commits: index store size, memory of the app, and
  the number of indexer runs, compared with one `tsserver` per worktree as the
  baseline this decision is meant to beat.

A benchmark target outside the default test run (as ADR 0136's highlighting
benchmarks) repeats the parse, load and lookup measurements, so a later change
can show it did not regress them.

### Ownership

- `ketplus-syntax`: tree-sitter runtime, grammars, `locals.scm` queries and the
  locals API, under its MPL 2.0 licence, available to the mobile app through the
  C interface.
- `core/` (both editions): the hover controller in `core/src/editor` (dwell,
  lookup order, cancellation when the mouse moves or the buffer changes), the
  SCIP reader and index store lookup, the indexer runner used for an on-demand
  request, and the hover card. Nothing in `core/` checks the edition.
- Pro (`modules/codeindex`, created with its first implementation): background
  scheduling tied to worktrees, commits and agent activity, the shared queue
  across windows, and store garbage collection. It drives the core runner through
  `KetPlusCM::*` targets.
- The hover card is a Faifo kit component: a small anchored card that renders a
  code block and Markdown with the kit's recipes, closes when the pointer leaves
  or a key is pressed, and follows light, dark and zoom. The kit's `Popover`
  is a titled panel for clicks, so a `HoverCard` widget goes into faifo-qt first.
  Nothing is added to `styleSheetFor` or `ThemePalette`.

## Licensing

- Linked into the app (through `ketplus-syntax`): the tree-sitter runtime and the
  `tree-sitter-typescript` and `tree-sitter-javascript` grammars, all MIT. The
  KétPlus `locals.scm` files derived from their queries keep the MIT notice.
  Later grammars are checked one by one; a grammar or query under another
  licence (for example queries copied from nvim-treesitter, Apache 2.0) needs its
  notice recorded, or its own decision if the licence is not permissive.
- The SCIP reader is written for KétPlus from the published schema
  (`sourcegraph/scip`, Apache 2.0); no schema-generated code is copied. Test
  fixture indexes are written by the test itself or by a pinned indexer and are
  checked in with their source.
- The indexers are separately installed external tools started across a process
  boundary and not redistributed: `scip-typescript`, `scip-go`, `scip-clang`
  (Apache 2.0), `scip-python` (MIT) and `rust-analyzer` (MIT or Apache 2.0).
  `docs/licensing.md` lists them as external tools, and each linked component is
  added to `docs/licensing.md` and `THIRD_PARTY_NOTICES.md` in the change that
  first links it.

## Consequences

Hover works on unsaved code for same-file symbols in milliseconds, with no
process per worktree. Cross-file answers carry compiler-accurate types and docs
for as long as the index matches the code, and say when it may not. Many
worktrees on one commit cost one index. Users install indexers themselves, and a
repository nobody indexed gets same-file answers only. Hover depends on ADR 0136's
tree-sitter runtime landing first; the SCIP reader and hover card can land before
it. An index is as current as its last run, so hovers in heavily edited files show
stale markers until the next index.

## Alternatives considered

- A language server per worktree: most accurate and live, but its memory grows
  with every worktree and every language, which is the cost this avoids.
- One shared language server across worktrees: servers hold one project view;
  switching roots or overlaying buffers from several worktrees is unsupported or
  fragile, and it still needs a server per language.
- LSIF: SCIP's predecessor; larger, JSON lines, and no longer developed upstream.
- ctags or the existing declaration index: names only, no types or docs.
- Linking libprotobuf: a large dependency for reading a handful of fields, with
  generated code to keep in sync; the wire format is small enough to read
  directly.
