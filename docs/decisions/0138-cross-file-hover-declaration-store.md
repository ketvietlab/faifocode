# 0138: Cross-file hover from a content-keyed declaration store

Status: accepted
Date: 2026-12-05

## Context

ADR 0137 answers hover from the open buffer's tree-sitter locals and leaves every
imported name without a card. It set aside SCIP indexes and a language server per
worktree: an index per commit goes stale in worktrees that agents edit without
committing, worktrees of one repository sit on many commits, and `tsserver` costs
gigabytes per window of worktrees.

Most of what a hover on an imported name is for is what the other file says about
it: its declaration and doc comment, as written. That needs no type checker, only
the import resolved to a file and that file's exports read, which tree-sitter does
in milliseconds per file.

## Decision

An imported name, or a member of a namespace import (`ns.member`, `ns.Type`), shows
the declaration and doc comment its module exports, with the module's path as the
card's footer. Inferred types stay out of scope.

- **Summaries (KetPlus Syntax).** `summarizeModule` reads a module's top-level
  statements into its exports (name, kind, the declaration up to its body, the
  comments above it), re-exports (`export … from`, `export *`, `export * as`, and
  names imported and exported again) and imports. A declaration is cut before a
  value over 1,500 bytes and stored at most 2,000 bytes. `importAt` names the import
  a name under the cursor comes from.
- **Store (`core/src/codeindex/DeclarationStore`).** One SQLite file per user,
  `<cache>/FaifoCode/declarations.sqlite` (WAL), through Qt Sql. A module is keyed by
  the Git blob id of its content, never by path, branch or commit: the same file in
  any worktree or commit is one row, and an edited file is a new key, so no row can
  go stale. Rows hold declarations as written and no path. A store of another
  format version is emptied.
- **Resolution (`ModuleResolver`).** As the compiler's bundler resolution does:
  relative specifiers with or without an extension, a `.js` specifier naming a `.ts`
  source, a `.ts` specifier in a shipped declaration file naming its `.d.ts`, directory `index` files, `baseUrl` and `paths` of the nearest tsconfig or
  jsconfig and the configs it extends (comments and trailing commas allowed),
  workspace packages listed by package.json `workspaces` or pnpm-workspace.yaml, and
  installed packages through package.json `exports` (`types`, `import`, `default`),
  `types` and `main`, and `@types`. `node:` built-ins are not resolved.
- **On demand (`DeclarationIndex`).** A hover resolves the specifier, hashes the
  target file and parses it only when the store lacks that content, then follows
  re-exports up to 8 levels. A file unchanged since the last lookup (same size and
  time) is not hashed again. There is no watcher and no background indexing: the
  store fills as people hover, and stays correct because it is keyed by content.
  When nothing resolves, there is no card: repeating the import statement, which is
  on screen, told the reader nothing.
- **Thread.** The lookup runs on the UI thread. A module is parsed once per content,
  in a few milliseconds; a barrel that re-exports many modules costs one parse each
  the first time.

## Measurement

Release build on the macOS build machine (Apple silicon), with
`faifocode_declaration_index_bench` on two worktrees of a private TypeScript monorepo
on two commits a week apart: 7,605 and 7,728 TypeScript/JavaScript files (82.6 and
80.2 MiB) that Git lists, without `node_modules`, `dist` and minified files.

| Step | Files read | Parsed | Time | Store |
| --- | --- | --- | --- | --- |
| Every file of the first worktree, empty store | 7,605 | 7,541 | 2.8 s (read and hash 2.1 s, parse 0.64 s on all cores, write 48 ms) | 6.3 MiB |
| Every file of the second worktree | 7,728 | 2,557 | 2.6 s | 8.5 MiB |
| The first worktree again | 7,605 | 0 | 2.1 s (store lookups 0.003 ms a file) | 8.5 MiB |

The store then held 10,098 modules (120 MiB of source) as 25,294 exports and
5,675 re-exports: about 7% of the source size. A parse takes 0.42 ms at the
median, 3.3 ms at the 95th percentile and 66-96 ms for the largest files.

Hover lookups of 3,000 import bindings taken from the first worktree:

| Store | Median | 95th percentile | 99th | Max |
| --- | --- | --- | --- | --- |
| Filled, first lookup in the process | 0.033 ms | 0.11 ms | 0.22 ms | 10.6 ms |
| Empty: modules parsed on demand (919 parsed) | 0.035 ms | 1.0 ms | 3.4 ms | 15.7 ms |
| Any, file seen before | 0.007 ms | 0.05 ms | 0.18 ms | 0.2 ms |

Of the 3,000, 1,492 found their declaration, 371 named `node:` built-ins, and 17
resolved to a module that does not export the name. 1,120 did not resolve: 895 name
packages that were not installed in the copy measured, 193 are URL imports
(`/…`) of browser code, and 32 relative imports point into build output. Of the
imports that resolve, 97% find their declaration. On demand, the store held 920
modules in 2.4 MiB after those lookups. The bench's own process peaked at 86 MiB
while reading every file to collect the bindings; the index itself keeps no file
contents.

## Consequences

Imported names show what their module says, across worktrees and commits, with one
store per user that only grows with distinct file contents. The store needs no
upkeep to stay correct; it does grow with every edited version of every hovered
file, so a later change adds removal of modules no lookup has used for a while.
Answers come from files on disk: an unsaved edit in another tab is seen after it
is saved. Inferred types (`const x = f()`), re-exports through `export =`,
CommonJS `module.exports`, `declare module "x"` blocks and `node:` built-ins get no
cross-file answer. Lite now links Qt Sql and its packages must deploy the SQLite
driver, as Pro's do.

## Alternatives considered

- SCIP indexes and a language server per worktree: see ADR 0137.
- Indexing every worktree in the background: costs a full parse of every tree on
  every checkout, for files nobody hovers; on-demand parsing already answers in
  milliseconds because the store is shared by content.
- GitHub's stack graphs (incremental name resolution, SQLite storage): the right
  idea at a much larger scope. Its archived Rust implementation and per-language
  rule files would be a large dependency to maintain; resolving only exports and
  imports keeps the scope small.
- A store keyed by path and modification time: cheaper to look up, but one row per
  worktree for identical files and stale rows after a checkout.
- Linking SQLite directly instead of Qt Sql: one more dependency to build on every
  platform; Pro already ships the Qt driver.
