# 0136: Highlight with tree-sitter, keep Lexilla as the fallback

Status: proposed
Date: 2026-12-04

## Context

The editor colours text with Lexilla lexers through the shared `ketplus-syntax`
library, which also serves the mobile app through its C interface. A lexer sees
characters, not structure. The cpp lexer used for JavaScript and TypeScript gives
every identifier one style, and it tells words apart only through a few flat
keyword lists. Function names, methods, properties, parameters, type names in
annotations and constants therefore share the plain-text colour, whatever the
scheme says. Schemes imported from VS Code or JetBrains style these separately,
so imported themes look flatter in the editor than in their source editor.

The `declaration` role (`.ketscheme.json` v1, ADR 0121) and the split JS/TS
keyword lists are the cheapest improvement inside the lexer model. They do not
reach identifiers, which is where most of the missing colour is.

## Decision

Move highlighting for the main languages to tree-sitter, inside `ketplus-syntax`,
and keep Lexilla for everything else and as the fallback.

- **Grammars.** Start with TypeScript, TSX and JavaScript, then Python, C, C++,
  Rust and Go. JSON, YAML and Markdown follow, with injections for fenced code
  blocks, embedded JSON and template strings where the grammar supports them.
  Grammars and their highlight queries are pinned by revision and built from
  source into `ketplus-syntax`; nothing is downloaded at run time.
- **Editor integration.** A tree-sitter document uses Scintilla container
  styling: the editor keeps the Scintilla document and applies styles from
  query captures for the requested range, the way a lexer would. Folding stays
  on Lexilla until tree-sitter folds are added separately.
- **Roles.** Captures map to a closed set of roles. The existing `function`,
  `variable` and `constant` roles start to apply to identifiers, and the scheme
  format gains `method`, `property`, `parameter` and `type.builtin`. `keyword`
  stays separate from `declaration`, as it is now. Every new role falls back to an existing one
  (`method` to `function`, `property` and `parameter` to `variable`,
  `type.builtin` to `type`), the same way `declaration` falls back to `keyword`,
  so installed schemes keep working without edits.
- **Imports.** The VS Code importer maps TextMate scopes to the new roles
  (`entity.name.function`, `meta.function-call`, `variable.parameter`,
  `variable.other.property`, `support.type.primitive` and similar) and the
  JetBrains importer maps `DEFAULT_INSTANCE_METHOD`, `DEFAULT_PARAMETER`,
  `DEFAULT_INSTANCE_FIELD` and related keys, replacing today's approximations.
- **Fallback.** Lexilla keeps every language without a grammar, and takes over
  for a tree-sitter language when the grammar fails to load, a file exceeds a
  size limit, or parsing exceeds its time budget.
- **Mobile app.** `ketplus-syntax` exposes the result through the same C
  interface: token values are appended, never renumbered, and a caller that does
  not know a new token shows its documented fallback. The mobile app adopts it
  when it moves its pin.

## Performance

Parsing is incremental. The editor reports each edit as a tree-sitter edit and
reparses, then queries only the visible range plus a margin. A first parse of a
large file and reparses run off the UI thread or within a time budget; until a
parse finishes, the previous styles stay. Files beyond the size limit use
Lexilla. Benchmarks on large TypeScript, C++ and minified JavaScript files decide
the limit and budget before the change ships.

## Licensing

The tree-sitter runtime and the grammars named above are MIT licensed. Each
grammar revision and its licence is recorded in `docs/licensing.md` and the
third-party notices before it ships, and a grammar under another licence needs
its own decision.

## Consequences

Identifiers get colour from structure instead of spelling, and imported themes
look closer to their source. `ketplus-syntax` grows by the runtime and the
grammar parsers, which affects binary size on desktop and mobile. Two highlighting
paths exist side by side, so tests cover both and the fallback switch. The work
lands in steps: runtime and TypeScript first behind the fallback, then each
language with its own tests.

## Alternatives considered

- More keyword lists and lexer heuristics: cheap, but cannot tell a function from
  a variable without parsing; the `declaration` split is as far as it goes.
- A language-server semantic-token layer: precise, but needs a server per
  language and a project setup, and gives nothing on a fresh file or on mobile.
  It can later refine tree-sitter colours where a server is available.
- TextMate grammars: match VS Code most closely, but need a regular-expression
  engine and scope-stack matching that are slower on large files and harder to
  run on mobile.
