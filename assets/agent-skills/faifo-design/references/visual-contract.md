# Visual contract

## Reference and identity

Dimensions are pinned to Shopify Polaris React **13.9.5**, polaris-tokens **9.4.2**,
standard theme. Do not mix the optional light-mobile theme into these responsive rules.
Sources: [Polaris](https://www.npmjs.com/package/@shopify/polaris/v/13.9.5) and
[tokens](https://www.npmjs.com/package/@shopify/polaris-tokens/v/9.4.2).
Faifo Blue (`#1746ff`) is the brand reference colour. The accent role (`--faifo-accent`) and
primary actions use the quieter `#365fd6` fill in both themes, with `#3151c6` on hover and `#2b46b7` when pressed.
White labels retain at least 5.58:1 contrast. Readable accent text has its own role
(`#1238db` light, `#9eb5ff` dark). The canonical
palette lives in `packages/faifo-design/src/foundations/tokens.css`; selection, focus,
topbar and chart roles consume it. Azure/cyan/deep reference colours are for identity
and illustration. Success, warning and danger retain their semantic colours.
Faifo Design uses Porto Faifo Sans for interface and display text, Porto Faifo Mono for
monospace text, and Inter as the sans fallback. The 400/500/600/700 weight roles
use their corresponding weights in Porto Faifo Sans. Use the `Icon` primitive for
functional glyphs. It renders Porto Faifo Symbols with 16, 20 and 24 optical sizes
and inherits `currentColor`. The KetSuite helper retains the Lucide ISC glyphs
for `handshake` and `fingerprint` until Porto Faifo has equivalents. Faifo Design retains
native navigation and ERP composition. Desktop density and side
labels are Faifo policy, not a claim of complete Shopify parity.

## Typography

Values are font-size / line-height / weight, in CSS px at a 16px root. Implement
through rem-based tokens so user text scaling remains possible.

| Role | Desktop >=768px | Mobile <768px | Owner |
| --- | --- | --- | --- |
| Page title | 24/28.8/600 | 16/19.2/600 | Page header |
| Modal title | 20/24/600 | 20/24/600 | Modal header |
| Working surface title | 14/20/600 | 14/20/600 | Surface |
| Group title | 14/20/600 | 14/20/600 | Section on a canvas or in a titled Surface; Section or flattened Surface directly in a modal |
| Item heading | 13/20/600 | 13/20/600 | Section or Surface nested inside a group |
| Body/table value | 13/20/400 | 13/20/400 | Content component |
| Field/column label | 13/20/500 | 13/20/500 | Field/table |
| Help/metadata | 12/16/400 | 12/16/400 | Field or content component |
| Editable value | 13/20/400 | 16/24/400 | Input/select/textarea |
| Default button label | 13/20/500 | 13/20/500 | Button |
| Compact button label | 12/16/500 | 12/16/500 | Button |

Polaris low-level Text sizes remain: bodyXs=11/12, bodySm=12/16, bodyMd=13/20,
bodyLg=14/20; headingXs=12/16, headingSm=13/20, headingMd=14/20, headingLg=20/24.
Large headings are 24/32, 30/40, 36/48 desktop and 20/24, 24/32, 30/40 mobile.
Use these large roles only in an explicit metric/editorial pattern, not operational
page headers. Status badges, identifiers and emphasized errors retain their own
documented component roles; do not infer a new type scale from an old hard-coded weight.

Page, Surface, Section and Field receive content; consumers do not restyle their
headings/labels. Do not add a description under an operational page title merely to
fill space. Put explanatory copy in its relevant region or empty state. Legacy
description props can remain for compatibility; their existence is not a new pattern.
Tone does not change size. Numeric values use tabular digits and appropriate alignment.
Normal body text stays 13px on mobile; editable text grows to 16px. Density and theme
never resize headings. Long text must wrap or use an explicit accessible truncation
contract; never shrink text to fit. Zero default outer text margins.

## Spacing and controls

| Relationship | Size | Owner |
| --- | --- | --- |
| Related actions | 8px | ActionGroup |
| Title block to content | 8px | Surface/Section |
| Surface/card inset | 16px desktop, 12px mobile | Surface/object card |
| Modal inset | 16px | Overlay |
| Modal head/footer band | 12px block, 16px inline; the close target never makes the head taller than the title line | ModalSheet |
| Form columns | 24px | Form layout |
| Form rows | 16px | Form layout |
| Field groups | 16px | Form layout |
| Card/working-section gap | 12px desktop / 8px mobile, `--faifo-layout-gap` | Parent layout |
| Page gutter | 12px desktop / 8px mobile, `--faifo-layout-gap` | Page; keep header and body aligned, with no additional shell inset |
| Reading width of a document-style page | 1200px max, centred, `--faifo-reading-width` | Page; app work surfaces stay full width |
| Default/prominent button and input height | 32px desktop, 36px mobile | Control |
| Opt-in `large` input/button height | 36px desktop, 44px mobile | Control; native and compound fields match actions |
| Explicit compact button height | 28px desktop, 32px mobile | Button |
| Button/input block / inline padding | 6 / 12px | Control |
| Button/input radius | 8px | Control |

`large` is an explicit size for touch-focused forms such as authentication. It keeps the
existing typography, radius, padding and state mechanics; density never selects it
automatically. Pass `size="large"` to Button/IconButton/LinkButton and TextField/Field.

Default/prominent Button maps to Polaris **large** to align with TextField. Compact
maps to medium and is not used to build a normal input/action row. Icon-with-text
uses the Button-owned 20px box and 2px inner gap; do not substitute the 8px group gap.
Textarea grows by rows/content. Native and compound controls use the same type and
geometry. Loading keeps the button's label/icon footprint and accessible name.

24px is the gap between form columns; the page gutter uses `--faifo-layout-gap`: 12px on desktop and 8px below
768px, including below a record body. The form-column
gap is Faifo policy (Polaris FormLayout.Group uses 12px); it separates complete fields,
not a label from its input. Form rows remain 16px; working-section gaps use `--faifo-layout-gap`. Stack gap aliases
are none=0, tight=4, compact=8, column=12, default/loose=12 desktop and 8 mobile. The last two are
compatibility aliases, not distinct density levels. Use pattern defaults before
choosing generic gaps. Parent presentation/theme CSS must not override a child's gap.

Labels sit above their controls at every width and in every container (L7, owner
26/11/2026): label, then control, then help and error, all on one start edge. The
label is 1px smaller than the input on desktop (12px; `--faifo-label-font-size`) and stays
13px below 768px, where the input is 16px. A
two-column Grid of fields or a default FormGrid keeps two columns until it is narrower
than 28rem, then gives every item a whole row. Modules do not position labels. Single
checkbox labels stay beside their box; a lone switch keeps its label beside it from
768px. Align input/action rows by control boxes,
not by wrappers whose label/help content differs.

A control is as wide as its value needs. A field states the length with `width`:
`xs` (7rem) for a rate, a percentage or a count of days; `sm` (11rem) for an amount,
a quantity, a date, a reference or a barcode; `md` (18rem) for a short choice such as
a unit, a group or a tax. The control keeps to the start of its column and never
grows past it; label, help and error keep the full column. A name, an address, a note or
a long choice (an account) sets no width and fills the column. Modules choose the
width from the value, never by CSS on the control.

Desktop table rows have a 40px dense baseline in all density presets; wrapped content
may increase height. Mobile row baselines are 44/52/60px for compact/default/comfortable.
Do not clip long content to enforce a fixed row height. Theme changes colour only.
FaifoTable columns opt into descriptive wrapping with `wrap: true`; the table owns
the preferred maximum text width and row growth. In a scrolling table, descriptive
columns retain a readable minimum (12rem, or 18rem for `width: 'wide'`); mobile scrolls
the table locally instead of squeezing words into one-character columns. Stacked
tables release that minimum. Keep identifiers and numeric columns concise.

For a paged/sortable collection whose columns must stay still as rows change, use
FaifoTable `layout: 'fixed'`. Column `width` hints set stable relative weights:
`narrow` 1, `medium` (default) 2, `wide` 3. The native colgroup owns the geometry;
the table scrolls within its region below its readable minimum. A mobile `stack`
releases the colgroup and minimum. Do not lock widths with product CSS or measurements
of whichever rows happen to be on the first page. A single-line cell that runs out of room
ends in an ellipsis instead of painting over the next column, and each line of a two-line
Stack cell ends in its own; a link or button directly in
the cell truncates itself and draws its focus ring inset. Cells with a Menu or popover stay
unclipped. Give long subjects `wrap: true` rather than relying on the ellipsis.
The list result footer is metadata on the canvas, not another framed surface.

## Application navigation

AppNavigation owns menu geometry, including NavigationToggle and the mobile drawer.
These are Faifo navigation roles, not a requirement to give every component one size.
Navigation groups default to exclusive accordions. Set `NavigationGroupData.exclusive`
to `false` for independently collapsible branches, and set each branch's `expanded`
to `true` to open all of them initially. This also applies to nested branches and
the mobile drawer; opening the drawer remains a separate action.
A group with `caret: true` gives every branch without leading content a 16px
chevron centred in the 20px leading box; it rotates 90 degrees while the branch is
open, with the fast motion token. Use it for document-style references, not app menus.

| Role | Desktop >=768px | Mobile <768px |
| --- | --- | --- |
| Root label | 14/20/500, primary text colour | Same |
| Child label | 13/20/400, secondary text colour | Same |
| Selected leaf | Its level's size, weight 500, primary text colour | Same |
| Single-line row minimum: root / child | 30 / 28px | 44 / 44px |
| Leading icon box | 20px | 20px |
| Gap between present icon / copy / count | 10px | 10px |
| Row gap | 2px | 2px |
| Row padding: root / child | 4px 8px / 2px 8px | Same |
| Menu opener and close button hit area | Hidden | 44 x 44px |

The sidebar is 228px wide; the mobile drawer is at most 320px and 86vw. First-level
child rows start 30px after the parent row, aligning plain child text with a parent
label that has a leading icon. Each deeper level advances 20px. A guide line is included in the indent, never added on top. Labels and
optional descriptions wrap and rows grow without truncation or font shrinking.
Optional leading content/counts consume width only when present; copy gets the
remaining width and counts do not shrink. Icon geometry uses the sidebar icon token,
never a typography token. Density does not resize menu rows, icons or labels.

CSS and drawer interaction runtime use the same <768px boundary. Opening, closing,
keyboard focus and native links remain component-owned. Verify long translations,
labels with/without icons and counts, nested levels, and crossing 767/768px while
the drawer is open. Do not reduce all labels to one size merely to unify metrics.

Write the phone boundary as `max-width: 47.9375rem` or `width < 48rem`; `max-width: 48rem`
also matches 768px, where the desktop shell and sidebar are already showing. A layout that
sits beside a sidebar decides on its own width (a container query on its pattern), not the
viewport: `RecordPage` moves its commands below the record's identity (title, status,
meta, path) under 48rem of page width, and the shared page band does the same on a phone.
A status or description never sits between the title and the buttons.
Text alignment is logical (`text-align: start|end`, inline-start edges), so tables, menus
and current-row marks follow `dir="rtl"`.

## Surface and border levels

| Level | Component | Treatment |
| --- | --- | --- |
| Canvas | Page/list/workspace | Faifo canvas colour; no frame around the entire page |
| Working surface | Surface/titled table on canvas | Surface fill, one subtle token border/radius, no default shadow |
| Overlay | Modal/Dialog/Popover | One outer surface with its component's elevation and backdrop behavior |

Only the page header may sit directly on canvas. All other content belongs to a
working surface; put block titles inside that surface, not above it on the canvas.

Section groups content within a level; it creates no new level. A nested Surface,
DataTable, Disclosure or Metric becomes flat inside a working surface/overlay: no
extra frame, fill, shadow or accumulated inset; keep its title/content and section
spacing. Context determines flattening; modules do not pass invented level props.
Prefer Section for an intentional inner group. A subtle reference well may retain a
tint without border. Do not remove a table's row separators when flattening its frame.

ContentCard and KanbanCard represent independently openable/movable/selectable objects;
they keep their own boundaries even inside a surface. This exception does not apply
to groups of form fields. A card with a link is pressed anywhere: its title link
covers the card and other controls stay above it (DS README, ContentCard). A table
on canvas can own one boundary; inside a modal it uses the modal's boundary. TabbedView/TabPanel add no second card or horizontal inset.

Peer groups of one surface — the sections of one record or form, in a modal or a
working Surface — are composed with `Stack({ divided: true })`:
the parent stack draws one hairline (`--faifo-panel-border`) between each, with the
stack gap above and below it. This is the rule, not an option: do not separate peer
groups with space alone, with a frame per group, or with module CSS. A single group
needs no divider; a group's own inner parts (fields, notices, an item heading) are
not peers of the groups and stay undivided inside it.
Flattening a child Disclosure or Surface removes its frame, never its parent's
divider. The divided Stack owns the edge in grouped and flat presentation.
Do not draw both a parent's closing border and a child's opening border for one edge.
A group heading takes the working-surface size (14/20/600), one step above the
13/20/400 body, wherever the group stands: on the canvas, inside a titled Surface, or
flattened into a modal. A heading nested inside a group is an item heading at
13/20/600. A RecordPage body is canvas, not one surface: each block of the record is
its own titled Surface (14/20/600), separated by the page's `--faifo-layout-gap`, never
wrapped in one card that then needs dividers. Inside a titled Surface the block title
and its divided groups share 14/20/600 (decided 2026-10-07): the title's place at the
top of the block and the hairline before each group carry the tier, so the groups are
always divided (`Stack({ divided: true })`) and never sit flush under the title with
space alone. Elsewhere, do not draw a tier with weight alone at the same size.
Keep title and body on the same inset. Use the relevant semantic tokens for each:

- **Boundary:** region against canvas, owned by Surface/Overlay.
- **Divider:** peer rows/sections/cells, owned by the parent collection/layout.
- **Control:** affordance for input/action, owned by that control.
- **State:** focus/selected/invalid, owned by the interactive component.

Focus, selection and error must not shift geometry. Use component-owned rings or
reserved borders, Faifo state tokens and accessible state attributes. A control border
does not count as an extra working surface. A shadow expresses overlay elevation;
do not add shadows to make ordinary groups look more important.

Elevation comes only from the `--faifo-shadow-*` tokens, which are layered and pick
their colour per scheme: `popover`/`float` for anchored overlays and toasts,
`dialog` for Modal and Dialog above the scrim. Never write a raw shadow. A resting
Button owns a one-hairline depth and goes flat when pressed; a Field stays flat. A
filled status Button is one colour edge to edge in every state. A focused Field
that is still invalid keeps its danger stroke and danger halo. State changes use
the fast motion token on colour, fill and stroke only; overlays do not animate in.
In dark, a disabled control is a translucent veil (`--faifo-interactive-disabled`) over
its surface, visible on the canvas and on a panel alike; do not replace it with a
surface colour or use it to cover content.
Under forced colours Button and Field redraw stroke, pressed and focus as outlines.

## CSS ownership

Use public components and --faifo-* semantic tokens. Product CSS must not set font-size,
line-height, font-weight, padding, margin, gap, border, fill, radius, shadow or inset
on DS hooks/private descendants, or override their tokens to restyle one route.
No revert-layer or unlayered override to bypass ownership. Runtime style values for
measured positions are allowed only in the owning component/runtime. Semantic rich
text, hidden form inputs and documented compatibility adapters are not imitation UI.

### Kanban drag targets

For a board lane, pass `KanbanGrid.dropTarget`, a localized `dropLabel` and
`emptyLabel`. The lane owns a minimum 12rem hit area even with zero cards and
keeps space after its last card droppable. This geometry belongs to the DS;
consumers must not implement lane height by inserting a fake card.
`KanbanCard.draggable` opts into native drag. The product runtime owns permitted
transitions, persistence and confirmation; it sets `data-drop-state` to `accept`
or `reject` for feedback and must keep a keyboard-accessible move command.
A drop must resolve the target lane, never require a target card.
`KanbanCard.href` makes the whole card the hit target (the title link covers it);
controls inside stay above it and drag still starts from the card. Consumers do
not add their own card click handlers or wrapping links.

ModalSheet dialog sizes: `small` (34rem) for short single-column forms,
`default` (56rem) for two-column forms or modest tables, and `large` (75rem)
for dense workspaces. `workspace` fills the available viewport width inside the
overlay's 24px desktop margin; use it for an explicitly requested spatial modal
with several working columns. On phones it follows the existing fullscreen
dialog contract. Choose by content structure, not field count. The modal layer
clips rather than scrolls: focus and in-body fragment navigation must leave the
header and footer stationary while the body owns scrolling.
Modal head and footer are bands around the work, as dense as a toolbar: about
49px and 57px on desktop with a 20/24 title and 32px buttons. Do not pad them
back to the 16px modal inset.
ConfirmDialog is a small centred dialog on desktop. Below 768px it fills the
available viewport, with no outer gap, radius or shadow, like every other modal.

`Button.logo` is an opt-in brand choice, not a new default control size. It owns
an 80×24px contained logo on a 112×48px minimum white stage, original brand colours,
a named native button and a visible check icon for `pressed`. White is deliberate
for third-party brand assets in both themes. Use a surrounding domain list for
ordering and filtering; never restyle the action's private image or selection hooks.

A checkbox or choice box aligns with the first line of its label, so a wrapped
label hangs below the text, not around the box. A one-line checkbox still sits
in the middle of the control height, level with the inputs beside it.

## Credential completion

Operational ERP fields retain `autocomplete="off"`. Public customer sign-in is a
scoped exception owned by the website authentication view: the login field uses
`username` and the password field uses `current-password` so password managers can
identify the credentials. This exception does not apply to ordinary website or ERP
forms. Keep the field associations and native password semantics.

### Image drop zones

`DropZone` owns one visible frame, its caption, hint, preview and focus/drag states.
Pass `preview={null}` for an empty square image target or `{ src, alt }` for an image.
The transparent native file input covers that frame and stays keyboard accessible;
do not render a separate image placeholder and native file chooser below it.
The application runtime owns file validation, transport and `dragging` state; it
must ignore uploads while disabled or saving. Keep any image viewer action separate
from the file input target. `FileUpload` remains the explicit native chooser variant.

For an editable collection, `DropZone variant="picture-grid"` owns the responsive
cards, add tile, native picker, selection feedback and action focus. The host owns
item identity, image sources, progress and mutations. See the design-system README's
**Picture-grid uploads** for the controlled contract.
Use `readOnly` to show the cards and their available item actions without the add tile.
Order is changed only through `onReorder` and its Move handle; a thumbnail never drags as a file.

### Scannable codes

`QrCode` draws a QR code as a server-rendered SVG, black on a white plate with its
quiet zone in both themes and in print; scanners need that contrast, so never tint
it or place it on a themed fill. `label` names what scanning does. Anything a person
must read without scanning (account, amount, reference) is written in `caption` or
beside the code, never only inside it. The consumer builds the payload; do not add
a separate QR library or draw codes with canvas. Where only an image fits (an `<img>` filled
by a script, a download), serve `qrSvg(value, { label })`, which draws the plate into
the file, and keep it inside the `qr-code` figure with its caption.

### Printed documents and signatures

A printed document (a voucher, a delivery note) is a standalone page composed of the
public components: a `Surface` for the document, `DescriptionList` for who and what
for, `DataTable` for the lines. Each place to sign is a `SignatureBlock` (role, how to
sign, room to sign, then the known name or a dotted line); set them in a `Grid`. Do
not make room to sign with empty elements, repeated line breaks or dotted text.
A document longer than a sheet groups what must stay together in `Stack print="keep"` (a line with
its figures; the last line with the closing and the signatures) and puts screen-only controls in
`Stack print="omit"`. Do not style page breaks from the product; the public components own them.

### Numbers typed by a person

Money and quantities a person types in their own language use `NumberField` or
`MoneyField` with `locale`: the field shows "1.800.000" and reads "28.600" as 28600
in Vietnamese, and the runtime submits the plain decimal. Never use a bare `Field`
with `inputMode="decimal"` for an amount, and never parse grouped text in the view.

### Entry rows on a phone

A stacked table has no header row. Inputs in an entry row's first cell show their
own labels there (the table owns that rule); give each such `Field` its real label
with `labelHidden`, never an empty label or a placeholder instead. A column of row
commands is `kind: 'actions'` so a stacked row shows them without the column name.
