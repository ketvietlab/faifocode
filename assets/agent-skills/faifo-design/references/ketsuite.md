# KetSuite composition

These are the Suite-specific contracts. Use the installed public APIs and preserve
permissions, native routes and form behavior while applying the visual contract.

## Collection lists

- A table's scroll region contains its inline size, so a wide table scrolls in that
  region and a wrapping Stack or list island keeps the available width. `Stack` keeps
  an `auto` column, so a Stack inside a table cell keeps its text width. Consumers must
  not clip the stack, give it a `minmax(0, 1fr)` track, shrink its children or override
  widths (DS README "Stack and local scrolling").

- SearchFilter owns a 48rem maximum inline size for the complete search/filter
  group, including applied facets. It fills narrower containers, stays aligned
  to the start of the collection, and wraps long facet content. Lists and modules
  do not override that width or stretch the input across the remaining page.

- Every AppShell requires an applications configuration and owns a 48px graphite
  AppSwitcher before the primary sidebar: 18px icons, 36px desktop controls,
  active app indicator, hover/focus names and native new-tab links. On mobile it is
  hidden until the menu opens; 44px controls sit inside the drawer focus boundary.
  KetSuite projects permitted deployment menus with `suiteApplications`: Kinh doanh/Sales and Website are enabled, Accounting/Flow/Phone/Chat are coming soon without URLs. Hide accounting and the duplicate Website destination from the principal menu; keep Website in the rail and put permitted administration links in its settings menu. Omit unavailable settings; never invent destinations or grant access through the registry.
  Omit `helpLabel` when guides are not ready; otherwise the question-mark footer button emits `faifo:screen-help-request` for
  screen-owned HelpDrawer content. The standard drawer is modeless 512px on the
  right for desktop, native fullscreen modal on mobile with focus/scroll return.
  MarkdownContent renders safe GFM through a host lexer. All ecosystem Mermaid
  diagrams use the public DS token-based light/dark theme and lazy rendering
  lifetime: the interface font at 13px (`--faifo-font-sans`), semantic node states and consistent connectors. Content
  may not override the theme; hosts supply pinned engines, the DS owns presentation. Below it, a settings
  gear opens a shared right-side Menu on click/touch or keyboard, never hover.
  Hosts supply `settings: { id, label, items }`; Escape closes this menu before the
  mobile drawer.
  Apps provide translated names and registry URLs; the DS never owns product URLs.
- The KetSuite shell uses `AppBrand` in the sidebar header and `AppShell.location` for the
  main-column organisation context and tools. It does not show breadcrumbs or a full-width
  global topbar. Standalone page patterns retain their context contract. Do not recreate shell
  chrome inside a module. Preserve the `backend.global-topbar` fragment slot despite its name.
- Global search is a compact dialog launcher, distinct from collection search. Preserve native
  links/GET fallback, Cmd/Ctrl+K, layered Escape, focus return and query drafts. See
  `docs/src/content/docs/ketsuite/design-system.md` for API examples.

- Every full-page collection uses the KétSuite `ListPage`/`ListScreen` composition: app shell with its location band, title with primary creation and collection actions, filters and table tools, then `FaifoTable` and result footer.
- Editing many rows in place (order lines, stock counts, price lists, live figures)
  uses `FaifoGrid` (`faifoGrid` island or `createFaifoGrid`), not an editable `FaifoTable`,
  `DataTable` or a column of form fields; reading a collection stays `FaifoTable`.
  A dialog that sets a quantity per variant is such a grid too: one row per variant
  with its values, price and quantity, not a table whose cells hold fields.
  The grid owns its fills, by cell: light green for a cell the reader may edit,
  light yellow for an edited cell until the host calls `markSaved()`, plain for
  read-only cells; a whole row is filled only when every cell is (all editable, or
  the row is new or moved). Kinds of new row (`newRows`), rules from row data
  (`lockedBy`, `minField`, `maxField`, `sets`), steps by another field (`tiers`, a
  price by quantity) and computed columns (`compute`) are grid config, not consumer
  scripts. The host owns saving; the grid commits an open
  editor on an outside press or submit and stops its form's submit while a cell is
  invalid. A paged grid passes its previous value as `carry` instead of keeping its
  own store of other pages' edits. Contract: DS README "Editable grids: FaifoGrid".
- `ListChrome.filterMenus` contains native Menu choices or DateRangePicker with
  `variant="filter"`, not FormGrid. Check individual control/label width and the
  opened phone disclosure; page overflow alone does not catch a collapsed input.
  CSR date-boundary updates synchronize the saved range display without another
  filter decision. The public runtime owns this observer and its disposal.
- Every full-page collection is client islands over one paged read (DS README
  "Collections are client islands"). Controls, results and footer islands share
  one store; the server renders the frame and a loading state from the URL and
  the first client render matches it. One read function returns `{ query, total,
  page, pages, rows, counts, isEmpty }` for one page (`pageSize` ≤ 100), with
  facet counts and the applied query so the URL can be corrected. Never load the
  whole collection in the browser or read per row.
- In a list island: real `href`s followed in place; push per decision; search
  debounced, first keystroke pushes then replaces; `popstate` never writes; a
  clamped page is replaced. Abort the previous read, ignore late answers, cache
  recent queries, dim (`data-dimmed`, `aria-busy`) after about 150ms instead of
  swapping to a skeleton; the first-load skeleton has the table's real height.
  States: loading, failed + retry, offline + retry (and on `online`), denied,
  empty on first use vs empty after filtering; omit counts after a failure. A
  polite live region announces only the result range; focus stays on the
  changed control. `PagerBar` keeps a step that reaches the end as the same
  element, a disabled link (`role="link"`, `aria-disabled`, `tabindex="-1"`, no
  `href`), so its focus outlasts the render; do not swap it for another element.
  `FaifoTable` is rendered in its server form inside the
  island; its `manager` mode is not the collection runtime.
  Its `loading: { rows, lines? }` owns decorative rows and disables selection before
  the first read; `busy` owns retained-result dimming. Client-only
  `selectionState: { ids, anchor?, onChange }` keeps selection through pure renders.
  Reset the associated native selection form on a new answer; `BulkActions` uses
  native reset for its clear command. Do not style table placeholders in the product.
  `ListChrome` wraps its filter controls within the available canvas at every width;
  a long group must not widen the shell.
  For controlled page selection use `bulkPresentation="replace"` so commands replace
  the query toolbar and cleared selection restores the query.
  Danger status badges use the component-owned `--faifo-badge-danger-text` token for
  small-text AA contrast on table/record surfaces; do not override its color in a list.
- Prefer column sorting through `FaifoTable`'s native `sortHref`/`sortLabel` and
  `sort`; do not duplicate it in a separate `ListChrome.sort` field. Stacked tables
  retain operable sortable headers on mobile. The list owns the allowed query values.
- A filter `Menu` whose trigger shows the choice in effect is named for both
  (`label: 'Cơ sở: Holiday Inn'`), as `DatePresetPicker` names its own. Its panel
  stays in the viewport through the runtime; do not move panels with CSS.
- New lists start as islands; an existing server-rendered list moves when it is
  next changed. Verify with the read contract, server/client render equality,
  a mutation-proven history harness and a slow read that dims.
- Declare the create link in `frame.chrome.create`; the shared list wrapper places it at the right of the title, above filters. Use `headerActions` for an explicit permission-controlled primary action. Do not put a create link into `actions`, the filter region, or module-local positioned markup.
- `actions` is for secondary collection commands beside the primary action in the header. Bulk operations go in `ListPage.selection` (KetSuite: `collectionSelection` with a `presentation: 'bar'` selection): while rows are selected, a `BulkActions` bar with the count and "Clear selection" replaces the filter row in place, beside the row checkboxes; it never adds a second bar or moves the primary action. Selection belongs to the visible page: server pagination, filtering and sorting start with nothing selected, as in Polaris and Gmail. Legacy screens may keep the header bulk menu until migrated. Preserve native links, permissions, query state and external bulk forms when moving controls. On narrow screens, the shared header stacks its action group beneath the title; modules must not override that layout.
- Existing inline creation forms (such as period closing) may remain in their documented disclosure/body compatibility boundary. Do not move a whole form into the header to imitate a create button.
- New list screens must include a rendered contract check for title/create, filters, tools and table ordering, including the absence of a create action when it is not authorized.

## Tabs

- Use `Tab` for one route-navigation item, `Tabs` for the navigation bar, `TabPanel` for panel content, and `TabbedView` for the complete bar-and-panel layout. Do not hand-build a tab bar or tab body in a feature module.
- KétSuite tabs are URL-backed navigation. Preserve native links and `aria-current="page"`; do not add ARIA `tablist`/`tab` behaviour unless the interaction is changed to an actual in-page tab widget with the full keyboard contract.
- A tabbed record modal must render through `TabbedView`. The runtime, not each module, owns the stable height, active-tab association, focus, and scroll container.
- `TabPanel` has no left or right padding. Horizontal spacing comes from the containing modal/page or an explicit child layout. Do not add module-specific margin or padding to imitate a panel inset.
- In a fixed-height tabbed surface, the tab bar stays visible and only `TabPanel` scrolls. The runtime sets that height from what it has actually rendered — the tallest tab shown so far, held as a min-height — so the surface never shrinks under the reader and a record whose tabs are all short is never given the height of the screen. Do not pin the height to the viewport.
- A module supplies tab identity, translated label, URL, visibility, and panel view only. It must not wrap each tab in a custom body shell.

## Opening a record: page, modal or peek

- No presentation is mandatory. Choose once per record kind, by what the
  record is, and use the same choice for its rows, cards and create action.
- Record page (`RecordPage`/`WorkspacePage`) for a workspace: several tabs or
  sections, money or line items, an activity log, work that outlasts a glance,
  a URL people share or open from several places. Hospitality reservations,
  stays and folios, orders and product templates are pages; creating one is a
  page too (`/<collection>/new`), not a modal.
- Record modal for a short record handled in the flow of a queue, where the
  reader goes straight back to the next row: catalogue entries, configuration
  items, triage tasks.
- Peek (`Peek` in a `PeekLayout`, non-modal, no backdrop) only as a first
  step from a dense spatial view (timeline, tape chart, board): summary, the
  two or three commands taken there, and the way to the page. Never the only
  way to edit the record. Contract below.
- Whatever the choice, the collection keeps its state in the URL; a page goes
  back through a header action carrying `returnTo`, a modal or peek closes onto
  the same scroll position and selection. Child actions are nested dialogs.
- The way back keeps the reader's place, not only the query: `returnTo` names
  the row (`rowAnchorHref`, `#row=<id>`); the collection uses
  `rememberRowAnchor` / `takeRowAnchor` / `restoreRowAnchor` and `FaifoTable`
  `currentRow` (start-edge accent bar, `aria-current` on the row link). Back
  and the page's native way back restore the row's position and table horizontal
  scroll. On leave, the runtime adds measured `top`/`left` to the `returnTo`
  fragment. An unmeasured shared link centres the row, focus lands on its
  link (or stays on the row's own action that opened a modal), and a row that left
  the results is announced. Do not keep the place
  in storage or scroll offsets alone.
- A stacked `FaifoTable` row is a phone summary: mark columns the record already
  shows as `priority: 'tertiary'` and the stack hides them (never the cell
  with the row link). Steps on a record page (amend, move, cancel) are dialogs
  owned by the page URL (`dialog=<step>`); a rejected submit reopens the step
  with `aria-invalid` on the field and the runtime focuses it.
- Do not put a workspace record in a modal to keep the list visible, and do
  not give a short catalogue entry a page of its own.

## Peek

Full contract: `packages/faifo-design/README.md` "Peek beside a spatial view".

- `PeekLayout({ peekId, main, peek })` docks the peek: a `--faifo-right-rail-width`
  rail one layout gap from the view from 64rem, a bottom sheet capped at 60dvh
  below 64rem. Do not build a drawer, side `ModalSheet` or custom rail for this.
- Head: eyebrow (code), title, status badges, tools (previous, next, the record
  as an expand icon, close) at the action target size with small glyphs. Body:
  description lists and short notes only. Foot: the state's commands on one
  row, at most one primary, omitted when none or while loading.
- The peek is in the URL (`peek=<id>`): open pushes, another item or the pager
  replaces, close pushes, Back/Forward restore without writing.
- Invokers carry `aria-controls=<peekId>`, the shown item `aria-current="true"`.
  The id sits on the layout's place, which stays in the DOM while closed, not on
  the `Peek`. Attach `attachPeekInteractions(layout)` once from the island; it
  owns focus, Escape and focus return. Do not hand-roll these.
- Loading keeps the frame with a skeleton; failure is a `Notice` with retry;
  a vanished record is an informational notice. Cache recent summaries and
  read ahead on hover/focus.

## Record modals

- `ModalSheet.size` owns width; product modules choose `small`, `default` or `large`,
  never a private CSS width. At a 16px root, centred dialogs are capped at 34rem
  (544px), 56rem (896px) and 75rem (1200px), respectively. Side sheets use 34rem
  for small/default and 56rem for large. Dialogs retain the owner's 24px viewport
  gutter on desktop; below 768px every non-embedded modal becomes fullscreen,
  except a ConfirmDialog, which stays a small centred card.
- Choose small for a short single-column form; default
  for ordinary record details and two-column forms; large for line-item tables,
  rich editors or the three-column purchase form. Choose once for the record,
  accounting for all its tabs; do not resize width as tabs change. A confirmation
  step rendered inside an existing record keeps that record's width.

- A separate confirmation before a hard-to-undo action is a `ConfirmDialog`,
  never a `ModalSheet` in its default side-sheet presentation and never a drawer.
  It is small by default. The title names the action ("Archive collection"), the
  message states the consequence, and the body does not repeat the title as a
  Notice heading. Put an impact notice or an acknowledgement checkbox in
  `details`, inside the form named by `confirmForm`; gate the button with
  `confirmDisabled`. Its footer always has the cancel link back to `closeHref`
  beside the confirm button; route a product command through
  `confirmName`/`confirmValue` rather than rebuilding the actions.

- `RecordForm.columns={3}` groups three peer controls in one row when the form
  container is at least 56rem wide on desktop. Smaller desktop containers use
  the default two-column form; mobile stacks the fields. The form owns column
  and row gaps; fields retain their label, help, error and full-span contracts.
- A form split into named `Section`s lays each section's fields with
  `FormGrid({ columns: 3, items })`. It measures its own width and takes three
  columns from 52rem on desktop, which a `default` dialog's body reaches; do
  not enlarge the dialog for three columns. Below that it keeps two columns,
  and a phone stacks them. `columns: 4` is for runs of short values: four
  columns from a 64rem group, three from 52rem, two below, and one column
  under 28rem. Keep labels, options and field messages short enough
  for a third of the dialog; put explanations once in muted section text or
  the form notice. Give repeated sections an `id` so `Section` names its
  region by its title (`aria-labelledby`). Source: design-system README
  "Fields in the sections of a longer form".
- The facts of a record page use `DescriptionList columns="auto"`: 12rem
  columns fitted to the list's width, at most four, so a wide page fills its
  row and its lists share their columns. A large record modal stacks its groups
  at the dialog's full width and uses `auto` too; small and default dialogs and
  cards keep a fixed count.
- A rail of things to act on (what blocks the record) sets
  `RecordPage asideWhenStacked="before"`: once the page stacks it leads the
  record, in document and keyboard order; a wide page keeps it in the rail
  column. Reference rails keep the default `after`. Source: design-system
  README "Facts and the rail on a record page". A native record page chooses
  this through its definition's `pageAsideWhenStacked` (the runtime keeps
  `before` for existing pages, so a reference rail sets `after`).
- A record page whose body holds a `FaifoGrid` (a document's lines) keeps the
  wide measure: its rail stacks below 91.5rem of page instead of squeezing the
  lines, with nothing to set. Fit the grid's columns to that measure (about
  1064px with the handle) so every column shows on a 1440px screen. Source:
  design-system README "Facts and the rail on a record page".
- `RecordPage.asideBreakpoint="wide"` (native `pageAsideBreakpoint`) asks for the same
  measure without a grid. Keep these mechanics in DS; consumers must not override
  container CSS.
- The record runtime asks before discarding typed input, and before a command
  whose `confirm` returns a question, in the shared small `ConfirmDialog`
  with Cancel focused — never the browser's `confirm()`. A read the server
  refuses (403) is titled as refused, without a retry. Source:
  `docs/src/content/docs/ketsuite/record-modal.md`.

- Define record modals with `RecordModalDefinition`; do not build a parallel overlay, history handler, loading state, or close flow in a module.
- Use `RecordModalForm` for forms and named record commands for mutations. Views never call `fetch`, mutate history, query the document, or refresh the collection themselves.
- Use `context.draft(name, fallback)` for textual/select values and `context.draftChecked(name, value, fallback)` for checkbox/radio state. Any control that triggers a view-state re-render must preserve the current form draft first.
- Tab switches preserve drafts without prompting. Closing the record or the top nested dialog checks only that layer for unsaved input and prompts before discarding it.
- Open nested record dialogs with `RecordDialogTrigger`/`data-record-dialog`. The record beneath must be inert while the dialog is open, and closing returns focus to the opener.
- Field refusals belong on the matching field through `context.fieldError`; only unmatched/general issues render as the layer notice. Do not erase entered values on loading, validation refusal, tab switch, or view-state change.
- A record with more than one declared tab uses the fixed-height modal contract. A record without tabs and nested dialogs size to content unless a separate documented workflow requires otherwise.

## Record pages for administration profiles

- An administration profile — a user, a role, an access policy — is read top
  to bottom, linked to, and returned to, so it is a record page at its own URL
  (`/admin/<things>/{id}`) in the shape below.
- A record page uses `RecordPage` at `width="default"` (56rem, no aside) and no
  tabs. Its blocks follow the reader's questions in order — who this is and how
  they sign in, where they are admitted, what they can do there, why (the roles),
  what changed — and each block is its own titled `Surface` (a card), returned as
  siblings so the record page body owns the gap between them. Put a block's own
  command in the Surface `actions` (tertiary, compact); the page header keeps the
  record's command group. A block's tabular content is a `DataTable` without a
  title, flattened by the card. Long or rarely read detail goes into a
  `Disclosure` or a nested dialog, never into a tab.
- Show authority the way the permission model decides it, not as stored rows:
  roles apply only where the person is admitted and only in their assigned scope;
  effective access is measured at one named workplace; an archived account, a
  workplace the person is not admitted to, or a managed role whose template moved
  on grants nothing, and the page says which. Read levels on the four-step scale
  (none, view, create and edit, manage).
- Build it on the record runtime: `defineRecordPageIsland({kind, client, export})`
  on the server and `createRecordPage(definition)` in the client bundle. The
  definition is the record's modal definition without `header`/`tabs`, with
  `body` for the sections and `pageActions` for the header's command group (one
  primary). Nested dialogs, commands, drafts, field refusals and
  `faifo:records-changed` behave as in the modal; `close`/`reload`/`open`/tab
  afters only close the top dialog, and the page itself never closes.
- The route preloads the record context (the envelope) and passes it with the
  title and trail as island props; the server writes `recordPageShell` and the
  client adopts the same markup, so the page neither fetches on arrival nor
  mismatches during hydration. The trail ends at the collection with the
  reader's `returnTo`, and the collection's rows link to the page carrying it.
- A record page reads as one long page: each group a PMS or CRM would put on a
  tab is a titled `Surface` block (title 14/20/600) on the canvas, and its peer
  groups are `Section`s (title 14/20/600 too) in `Stack({ divided: true })`, one
  hairline between them. Tabs stay only where a block is a separate workspace.
- Creating a short profile may stay a modal over the collection
  (`record=<kind>:new`); after creating, the command navigates to the new page. A link written for the old
  modal (`?record=<kind>:<id>`) redirects to the page.


## Image upload fields

Always use the public `ImageDropZone` thumbnail surface for image upload fields.
In record modals use `RecordImageField`, which adapts it to the disposable record
runtime. Reuse this for product template/variant images and care checkpoint photos.
Keep the native file input accessible but visually hidden. Show the existing image
in the same tile, with choose/replace and remove actions inside its boundary; allow
dropping onto that tile. Preserve upload validation, permission checks, busy/errors,
and keyboard file selection. Generic FileUpload/DropZone remain for non-image files.
The DS owns thumbnail geometry, picker visibility and action spacing; product code
supplies image URLs, translated labels and commands. Never substitute a “has image”
badge for the actual preview. Do not display that badge as proof the file loaded.

## Fixed dashboard periods

For CRM/customer-care dashboards that only allow reporting presets, use the public
`DatePresetPicker`. Do not compose a date input or a DateRangePicker with hidden calendar controls.
The trigger displays only the selected preset, has an accessible label, sizes to its
content, and sits immediately before the primary action in the page title row.
Selecting a native menu link applies that period immediately; there is no Apply command.
The menu owns popup spacing, control height, single-selection semantics and keyboard behavior.

Pass `today` as a civil YYYY-MM-DD in the business timezone. `resolveDatePreset` returns
inclusive boundaries: weeks start Monday; this week/month/year covers the full calendar
period; rolling 7/30/90-day ranges include today. Consumers preserve unrelated query filters
and remove obsolete custom `from`/`to` values when changing a fixed period. Keep the 11
public choices (today, yesterday, last 7 days, this/last week, last 30 days, this/last month,
last 90 days, this/last year) and translate their labels through the component.

## Temporal record fields

Record `Field` specifications with type `date` use DatePicker; `datetime-local`
uses DateTimePicker. A date popup anchors to its whole control, commits valid
selection on close, and discards an incomplete selection. Short scheduling dialogs
use ModalSheet small. DateTimePicker progressively enhances one native wall-time
field into date/time controls; its disposable runtime owns synchronization and
validation. Preserve the canonical name, permission state, help and validation.
Days are written and typed in the order of the field's `locale` (English month first),
never the browser's: the enhanced DatePicker shows its `date-entry` text field and keeps
the native date field hidden as the submitted ISO value. Pass the screen's locale.

`EmptyState` keeps complete, unbroken search terms inside narrow panels. Its grid and wrapping
are owned by the public component; do not clip or truncate the message in a list consumer.
Catalogue specimen: `empty-long-content`.

### CSR accounting consumers

`AppTopbar.search.mode="link"` leads directly to a search workspace and emits no
native dialog/template/noscript subtree; `dialog` remains the default. `ListPage`
accepts `busy` and `dimmed`: an island owns delay, stale reads and disposal; the
pattern owns `aria-busy` and `--faifo-opacity-pending`. `Peek.closeControl` accepts a
public client trigger while keeping the summary non-modal. `ConfirmDialog` accepts
`mode="client"`; its cancel command is handled by the client modal owner.

Client-read record pages own `tab`, `dialog` and `dialogId` in browser history and
retain their list trail. Record commands retain an idempotency intent across an
uncertain response; changed input receives another intent, and success clears it.
`recordChanged` exposes captured parent edits to a child decision; a posting
confirmation must require saving those edits first. Runtime effects remain in the
island. Static SSR shell props never carry business data, rights or field options.
Peer Sections inside one Surface or modal use `Stack({ divided: true })`; its
existing token hairline is mandatory, including in CSR presenters.

### Exact values in adaptive metric cards

Compose financial metrics with `CardGrid({ minimum: "wide" })`. Metric owns the bounded text column and wraps long exact values. Keep full amounts; no consumer descendant override. Public contract: design-system README, specimen `metric-exact-long-value`, Account producer tests and mutations. Account mock records compose inline Surface cards without tabs by the explicit user decision; peer sections inside each card remain divided.

### Sidebar island slot height

AppShell gives its sidebar's only child the available block size, including a disposable island wrapper. Navigation keeps its viewport geometry and internal scrolling; consumers do not patch sidebar descendants. Producer CSS check/mutation and Account browser geometry cover this contract. Account's breadcrumb-free canvas is an explicit user choice and still exposes a separate list-return link.

Record runtime exposes `draftScope` (`record` / `dialog`) to namespace input IDs by owning layer. Route dialog metadata is present on both layers and must not determine control IDs. A refused submit focuses the first invalid control after rendering the retained draft.

## Child grids and record drafts

A record hosting FaifoGrid must register the canonical empty `FaifoGridPosted` value as
its initial draft: `{ added: [], updated: [], removed: [], order: null }`. The grid
writes this value on mount. Registering an empty string instead makes an untouched
record appear changed. Preserve nonempty carried drafts; reverting to the canonical
empty change-set must clear the dirty guard without disabling protection for real edits.


### Dependent edit intent in FaifoGrid

A serialized column may declare `writeSets` for constant dependent values applied after a successful write (including a computed inverse). Use this for user-owned intent, such as choosing a product/unit to restore automatic pricing or entering a price/margin to choose manual pricing. Failed inverse writes do not apply these values. Declare boolean `draftFlags` when that intent must survive draft restoration after column writers replay. Row, tier and column lock flags are excluded; undeclared fields and non-boolean values are ignored. These flags never replace server authorization or server-owned amounts. The order-lines catalogue specimen demonstrates automatic/manual intent.
