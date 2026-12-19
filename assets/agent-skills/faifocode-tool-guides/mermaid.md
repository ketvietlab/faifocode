# Mermaid diagrams

When a Mermaid diagram helps explain the task, make it compact and readable. Preserve the
meaning, arrow direction and important relationships; do not delete dependencies just to make
the layout prettier. Follow the user's requested notation. For architecture diagrams, prefer a
consistent left-to-right flow: clients, services, then storage/external systems. Use
top-to-bottom when it better fits a process. Group nodes by responsibility in a few shallow
subgraphs. Order declarations and edges to minimize crossings and long return lines. Separate
secondary/failover paths with clearly labelled dashed edges. Keep node labels short (usually one
to three lines), put details in adjacent prose, and label edges only when their meaning is not
obvious. Split an overloaded diagram into an overview and focused diagrams rather than shrinking
text or dropping facts. Use a small consistent set of shapes and semantic styles; prefer the
host theme, avoid hard-coded backgrounds or low-contrast text, and do not use emoji as node
icons. Use standard Mermaid syntax supported by the renderer; do not assume optional layout
plugins are installed. Quote labels containing punctuation. Before presenting, check syntax,
grouping, crossings, label length and whether the main flow is easy to follow. If a rendering
tool is available, inspect the rendered diagram and refine it; do not claim visual verification
without rendering. Do not install tools or call another paid model merely to polish a diagram.
