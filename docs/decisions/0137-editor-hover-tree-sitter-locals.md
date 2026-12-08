# 0137: Editor hover from tree-sitter locals

Status: accepted
Date: 2026-12-05

## Context

Resting the mouse on an identifier in the editor shows nothing. Editors usually
answer that from a language server. A server per language and per worktree is
too heavy for how FaifoCode is used: one window often holds many worktrees of the
same repository while agents edit them in the background, and `tsserver` or
`clangd` each take hundreds of megabytes to gigabytes per project. ADR 0135
already starts clangd on demand for C/C++ navigation; hover should not make that
the default for every language.

Two cheaper sources were considered:

- **tree-sitter** (ADR 0136 chose it for highlighting) parses the open buffer in
  milliseconds and follows unsaved edits. With a `locals.scm` query it can
  resolve a name to its definition in the same file and read what is written
  there: the declaration, the doc comment above it and any type annotation.
  It cannot infer types or see other files.
- **SCIP** (the `sourcegraph/scip` protobuf schema) is a precomputed index that
  compiler-backed indexers write: every occurrence with its symbol, and for each
  symbol its documentation and a signature with inferred types. It covers
  cross-file and library symbols, but only as of the revision that was indexed.

Both were implemented and measured. This decision keeps the first and sets the
second aside; the measurements and reasons are below.

## Decision

Hover answers from tree-sitter locals of the current buffer, and from nothing
else:

1. A name that resolves to a definition in the same file shows, as written in the
   buffer, the declaration (up to its body, at most 12 lines), the doc comment
   with JSDoc tags as Markdown, and the type annotation if there is one. A
   parameter shows `(parameter) name: type` and its `@param` text. An import
   binding gets what ADR 0138 finds in the other file, or no card.
2. Any other name gets no card. No project index is read or written, and no
   language server is started for hover.

TypeScript and JavaScript (with TSX/JSX) come first. Other languages follow, each
with its grammar and its `locals.scm`, when their grammars land in KetPlus Syntax.

### tree-sitter locals

- The runtime, grammars and queries live in KetPlus Syntax, as ADR 0136 decided
  for highlighting. Its lexer keeps the tree of the buffer and offers, through a
  private lexer call, the definition a byte offset resolves to (kind, name,
  signature, comment and type annotation ranges). Hover and highlighting use one
  incremental parse; hover reparses only when an edit has not been styled yet.
- Definitions carry a kind (parameter, variable, function, class, type, import).
  A reference that resolves to a parameter is styled with the `parameter` role,
  any other local `variable`, as VS Code colours them; schemes that do not set
  `parameter` fall back to `variable`.
- The hover never guesses types. When ADR 0136's fallback applies (no grammar,
  file above the size limit, parse over its 250 ms budget) there is no tree and
  no card.
- The lookup resolves within the top-level statement around the name, then among
  top-level declarations that mention it, so it does not walk the whole file. It
  runs on the UI thread.
- The card is the Faifo kit's `HoverCard` (a code block and Markdown with the
  kit's recipes, anchored to the name, closing when the pointer leaves or a key
  is pressed, following light, dark and zoom), and its dwell delay comes from the
  kit's recipe. Nothing is added to `styleSheetFor` or `ThemePalette`.

### Measurement

Release build on the macOS build machine, a 1 MiB TypeScript file of 8,685
functions:

- parse 120-133 ms; one-byte reparse 5-16 ms;
- hover lookup 0.3-0.5 ms; first module-level lookup 0.3 ms;
- colouring a 4 KB window 1.1 ms;
- a tree takes about 45 bytes per source byte: 0.7 MiB for a 10 KiB file,
  4.5 MiB for 100 KiB; 20 buffers of 100 KiB add 124 MiB and 0.5 s to open and
  style, against 34 MiB without a tree.

`faifocode_editor_hover_tests` keeps a coarse guard on lookup time in a large
buffer.

### Ownership

- KetPlus Syntax: tree-sitter runtime, grammars, `locals.scm` queries and the
  definition lookup, under its MPL 2.0 licence.
- `core/` (both editions): the hover controller (`core/src/editor/EditorHover`)
  and the hover text (`core/src/editor/HoverContent`). Nothing checks the edition.
- faifo-qt: the `HoverCard` widget and its recipe.

## Licensing

Linked into the app through KetPlus Syntax: the tree-sitter runtime and the
`tree-sitter-typescript` and `tree-sitter-javascript` grammars, all MIT, with
their notices in `docs/licensing.md`, `THIRD_PARTY_NOTICES.md` and the shipped
licence directory. KetPlus Syntax's `locals.scm` files derived from the grammars'
queries keep the MIT notice. Later grammars are checked one by one. No indexer or
language server is started or listed.

## Consequences

Hover works on unsaved code for same-file names in under a millisecond, with no
process, index or cache per worktree, so it costs the same with one worktree or
forty. It cannot answer for imported, library or inferred types: hovering a
call into another module or an untyped variable shows the local declaration or
nothing. Code whose types are built at runtime gets no more from hover than from
reading the file. Cross-file hover waits for a source that stays correct while
agents edit many worktrees at once and costs little per worktree; a later
decision can add one.

## Alternatives considered

- **SCIP indexes in a per-user store** (implemented in the first version of this
  change, then removed). A reader of the protobuf wire format without a protobuf
  library, a store keyed by repository, commit and project shared by worktrees on
  one commit, a line diff to carry positions into edited files, and
  `scip-typescript` run on request at low priority. Measured: an index of 200,
  1,000 and 3,000 documents (11, 57 and 171 MiB) opens in 1.7, 8 and 24 ms and a
  hover takes 0.05 ms; `scip-typescript` 0.6.2 indexes 100, 500 and 2,000 files
  (12k, 58k and 232k lines) in 0.5, 1.0 and 2.6 s with a peak of 284, 422 and
  931 MiB, writing 2.6, 13.5 and 54.6 MiB. Lookups were fast, but the index fit
  the usage badly:
  - agents edit worktrees continuously and rarely commit, so the files a user
    hovers are the ones the index has gone stale for, and the line diff can only
    drop their answers;
  - worktrees of a busy repository sit on many different commits (one observed
    working set: 37 worktrees on about 27 merge bases, about 1.85 million lines
    of TypeScript each), so sharing one index per commit saves little, and the
    store churns through indexes of 50-200 MiB each;
  - an indexer on a project of that size needs a heap above Node's defaults and
    minutes of CPU per commit;
  - much of the code in such projects types its records at runtime, so even a
    fresh index often has only `Record<string, unknown>` to show;
  - about 2,000 lines of reader, store, runner and line-diff code to maintain
    for those answers.
- **A language server per worktree** (`tsserver` as the baseline): most accurate
  and live, but measured at 6.0 GiB for 10 worktrees of a 2,000-file project
  (3.2 GiB for 500 files), growing with every worktree and every language.
- **One shared language server across worktrees:** servers hold one project
  view; switching roots or overlaying buffers from several worktrees is
  unsupported or fragile, and it still needs a server per language.
- **LSIF:** SCIP's predecessor; larger, JSON lines, and no longer developed.
- **ctags or the existing declaration index:** names only, no types or docs.
