---
name: frontend-design
description: Design, implement and review coherent interfaces. Follow the project's visual conventions, compose shared layout patterns, and verify rendered forms, data displays and page widths.
---

# Frontend Design

## Establish the visual direction

1. Follow the design system the user names or supplies.
2. Otherwise inspect the repository's UI kit, tokens, shared layouts and nearby
   screens. Use the project's design system or established visual conventions.
3. If the project has neither and the task needs a visual direction, ask one
   concise question before designing. Offer options appropriate to the product,
   including Faifo Design when it fits. If the user delegated the choice,
   choose a suitable direction and state it. Reviews assess the supplied work
   against its existing criteria and can record missing criteria.

Keep the product's renderer and use its public components, styles and tokens.
For native apps, use their native kit and its sizing and accessibility contracts.
Before adding a component or variant, find the nearest existing example and
confirm the exact import, option or token against the installed version's public
API. Check the package exports, repository source or generated catalogue.

## Compose forms, data and page shells

- Find the existing page shell or width preset for the navigation group.
  Keep sibling pages and tabs on the same shell width, horizontal gutters and
  alignment. Use an existing wide or full-width layout when the workflow needs
  it. Keep the page shell separate from a form, table or reading column inside it.
- Lay out related form fields using the shared form grid and the width actually
  available after sidebars and padding. Group short peer fields into additional
  columns where the pattern supports it. Keep labels, values and errors readable.
  Give long text and complex controls the span they need. Preserve reading and
  keyboard order as the layout reflows.
- Use the shared facts grid for label–value data and the shared table for tabular
  data. Keep short identifiers, numbers and actions compact. Let descriptive
  columns use the flexible space with the table's wrapping or overflow behavior.
- Reuse the product's hierarchy, control sizes and spacing. A new visual
  direction should serve the task and establish repeatable component and layout
  choices for later screens.

## Verify the rendered result

At a representative narrow and wide size, check the available content width,
the resulting grid columns and any clipping or unusable whitespace. If a
threshold changed, check both sides of it. When changing a shared shell or
adding a sibling page, compare the content edges and gutters in a neighboring
tab at the same viewport or window size and zoom. Exercise the affected
interactions and report any checks you could not run.

When reviewing a diff, check for duplicate components, local width overrides,
unsupported props and raw values with a shared token. Report each concrete
deviation with its location and the existing contract it should follow.
