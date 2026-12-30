import { BrowserApiError } from "./errors.mjs";

// Targets that name an element by what it is rather than by a snapshot ref: a role and an
// accessible name, or a cell of a table or grid. Both are resolved in the page as it is when
// the action runs, and must match exactly one element.

const TABLES = "table, [role='table'], [role='grid'], [role='treegrid']";
const CONTROLS = "input:not([type='hidden']), textarea, select, [contenteditable='true'], [role='checkbox'], [role='switch']";

export const isNamedTarget = (target) => Boolean(target?.role || target?.cell);

export const targetSummary = ({ role, name, cell }) =>
  cell ? { role: "cell", name: `${cell.column} @ ${cell.row}` } : { role, name: name ?? "" };

async function single(locator, target, timeout, signal) {
  const visible = locator.filter({ visible: true });
  try {
    await visible.first().waitFor({ state: "attached", timeout, signal });
  } catch (error) {
    if (signal?.aborted || error?.name !== "TimeoutError") throw error;
    throw new BrowserApiError("TARGET_NOT_FOUND", "No visible element matches the target", { target });
  }
  const count = await visible.count();
  if (count > 1) {
    throw new BrowserApiError(
      "AMBIGUOUS_TARGET",
      `${count} elements match the target; add "in" with a CSS selector, or use a nodeRef`,
      { target, count },
    );
  }
  return visible.first();
}

// Runs in the page. Returns the cell, or an error naming what could not be matched.
function findCell(table, { row, column }) {
  const text = (element) => String(element.innerText ?? element.textContent ?? "").replace(/\s+/g, " ").trim();
  const own = (element) => element.closest("table, [role='table'], [role='grid'], [role='treegrid']") === table;
  const rows = [...table.querySelectorAll("tr, [role='row']")].filter(own);
  const cellsOf = (line) => [...line.querySelectorAll("th, td, [role='gridcell'], [role='cell'], [role='columnheader'], [role='rowheader']")]
    .filter((cell) => cell.closest("tr, [role='row']") === line);
  // Columns are counted 1-based, through colspan, unless the cell states its aria-colindex.
  const columns = (line) => {
    let next = 1;
    return cellsOf(line).map((cell) => {
      const index = Number(cell.getAttribute("aria-colindex")) || next;
      next = index + (cell.colSpan || 1);
      return { cell, index };
    });
  };
  const isHeader = (line) => {
    const cells = cellsOf(line);
    return Boolean(line.closest("thead")) ||
      (cells.length > 0 && cells.every((cell) => cell.tagName === "TH" || cell.getAttribute("role") === "columnheader"));
  };
  let columnIndex = typeof column === "number" ? column : null;
  if (columnIndex === null) {
    const matches = new Set(
      rows.filter(isHeader).flatMap(columns).filter(({ cell }) => text(cell) === column).map(({ index }) => index),
    );
    if (matches.size !== 1) return { error: `${matches.size} column headers read "${column}"` };
    columnIndex = [...matches][0];
  }
  const data = rows.filter((line) => !isHeader(line));
  let line;
  if (typeof row === "number") {
    line = data[row - 1];
    if (!line) return { error: `The table has ${data.length} rows` };
  } else {
    const matches = data.filter((candidate) => cellsOf(candidate).some((cell) => text(cell) === row));
    if (matches.length !== 1) return { error: `${matches.length} rows have a cell reading "${row}"` };
    line = matches[0];
  }
  const found = columns(line).find(({ index }) => index === columnIndex);
  return found ? { cell: found.cell } : { error: `The row has no column ${columnIndex}` };
}

async function cellHandle(page, target, action, { timeout, signal }) {
  const { cell, in: scope } = target;
  const locator = scope === undefined
    ? page.locator(`css=${TABLES}`)
    : page.locator(`css=:is(${scope}):is(${TABLES}), :is(${scope}) :is(${TABLES})`);
  const table = await single(locator, target, timeout, signal);
  const result = await table.evaluateHandle(findCell, cell);
  const error = await result.evaluate((value) => value.error ?? null);
  if (error) {
    await result.dispose();
    throw new BrowserApiError("TARGET_NOT_FOUND", error, { target });
  }
  const property = await result.getProperty("cell");
  const found = property.asElement();
  await result.dispose();
  if (!["fill", "select", "check"].includes(action.type)) return found;
  const controls = await found.$$(CONTROLS);
  if (controls.length === 1) return controls[0];
  if (controls.length > 1) {
    throw new BrowserApiError("AMBIGUOUS_TARGET", `The cell holds ${controls.length} fields`, { target });
  }
  if (action.type !== "fill") {
    throw new BrowserApiError("TARGET_NOT_FOUND", "The cell holds no field", { target });
  }
  // An editor that appears on double click, as spreadsheet grids have.
  await found.dblclick({ timeout, signal });
  const editor = await page.evaluateHandle(() => {
    const active = document.activeElement;
    return active && active !== document.body &&
      (active.isContentEditable || ["INPUT", "TEXTAREA"].includes(active.tagName)) ? active : null;
  });
  const element = editor.asElement();
  if (!element) throw new BrowserApiError("TARGET_NOT_FOUND", "The cell opened no editor", { target });
  return element;
}

export async function resolveTarget(page, target, action, options) {
  if (target.cell) return cellHandle(page, target, action, options);
  const scope = target.in === undefined ? page : page.locator(`css=${target.in}`);
  const locator = scope.getByRole(target.role, {
    ...(target.name === undefined ? {} : { name: target.name, exact: target.exact ?? true }),
  });
  const found = await single(locator, target, options.timeout, options.signal);
  return found.elementHandle({ timeout: options.timeout });
}
