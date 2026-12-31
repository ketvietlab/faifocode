import fs from "node:fs/promises";
import path from "node:path";
import { PNG } from "pngjs";
import { BrowserApiError, assertApi } from "./errors.mjs";
import { assertValidSelector } from "./observation.mjs";

// Screenshots beyond the plain viewport one: the whole page or one element, with regions
// masked or boxed, and a copy saved where the caller asks.

const PNG_SIGNATURE = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);
const MAX_ANNOTATED_MATCHES = 50;
const MARK = [220, 0, 40, 255];
// 3 x 5 digits 0-9, three bits per row.
const GLYPHS = ["111101101101111", "010110010010111", "111001111100111", "111001111001111", "101101111001001",
  "111100111001111", "111100111101111", "111001001001001", "111101111101111", "111101111001111"];

export const isAltered = ({ fullPage, selector, target, mask, annotate }) =>
  Boolean(fullPage || selector || target || mask?.length || annotate?.length);

function paint(image, x, y, width, height, color) {
  for (let row = Math.max(0, y); row < Math.min(image.height, y + height); row += 1) {
    for (let column = Math.max(0, x); column < Math.min(image.width, x + width); column += 1) {
      image.data.set(color, (row * image.width + column) * 4);
    }
  }
}

// Draws each box's outline and its number on the capture; the page itself is not touched.
export function drawMarks(bytes, marks, scale) {
  const image = PNG.sync.read(bytes);
  const unit = Math.max(1, Math.round(scale));
  const line = 3 * unit;
  const dot = 2 * unit;
  for (const { number, box } of marks) {
    const [x, y, width, height] = [box.x, box.y, box.width, box.height].map((value) => Math.round(value * scale));
    paint(image, x - line, y - line, width + 2 * line, line, MARK);
    paint(image, x - line, y + height, width + 2 * line, line, MARK);
    paint(image, x - line, y, line, height, MARK);
    paint(image, x + width, y, line, height, MARK);
    const text = String(number);
    const badge = { width: (text.length * 4 + 1) * dot, height: 7 * dot };
    const left = Math.max(0, x - line);
    const top = Math.max(0, y - line - badge.height);
    paint(image, left, top, badge.width, badge.height, MARK);
    [...text].forEach((digit, index) => {
      [...GLYPHS[Number(digit)]].forEach((bit, position) => {
        if (bit === "1") {
          paint(image, left + (1 + index * 4 + (position % 3)) * dot, top + (1 + Math.floor(position / 3)) * dot, dot, dot, [255, 255, 255, 255]);
        }
      });
    });
  }
  return PNG.sync.write(image);
}

async function matches(page, selector, name) {
  await assertValidSelector(page, selector, name);
  const locator = page.locator(`css=${selector}`);
  return { locator, count: await locator.count() };
}

// `element` is the handle of a nodeRef or selector capture, or null.
export async function takeScreenshot(page, { element, fullPage = false, mask = [], annotate = [] }, environment, maxPixels, timeout, preserveRendering = false) {
  const masks = [];
  const masked = [];
  for (const selector of mask) {
    const { locator, count } = await matches(page, selector, "mask");
    // A selector that matches nothing would leave what it was meant to hide in the picture.
    assertApi(count > 0, "MASK_NOT_FOUND", `The mask selector matches nothing: ${selector}`);
    masks.push(locator);
    masked.push({ selector, count });
  }
  const scale = environment.deviceScaleFactor;
  if (fullPage) {
    const size = await page.evaluate(() => ({
      width: document.documentElement.scrollWidth,
      height: document.documentElement.scrollHeight,
    }));
    assertApi(size.width * size.height * scale * scale <= maxPixels, "CAPTURE_TOO_LARGE", "The page is too large to capture whole", size);
  }
  // The parity stability check samples the live page. Keep Playwright from
  // changing animations or inline caret styles between those samples.
  const options = { type: "png", animations: preserveRendering ? "allow" : "disabled",
    caret: preserveRendering ? "initial" : "hide", timeout, ...(masks.length ? { mask: masks } : {}) };
  let bytes = element ? await element.screenshot(options) : await page.screenshot({ ...options, fullPage });
  if (annotate.length === 0) return { bytes, masked };

  const origin = element
    ? await element.boundingBox()
    : fullPage
      ? await page.evaluate(() => ({ x: -window.scrollX, y: -window.scrollY }))
      : { x: 0, y: 0 };
  const marks = [];
  const annotations = [];
  let number = 0;
  for (const { selector, label } of annotate) {
    const { locator, count } = await matches(page, selector, "annotate");
    assertApi(count > 0, "ANNOTATION_NOT_FOUND", `The annotate selector matches nothing: ${selector}`);
    number += 1;
    let drawn = 0;
    for (let index = 0; index < Math.min(count, MAX_ANNOTATED_MATCHES); index += 1) {
      const box = await locator.nth(index).boundingBox();
      if (!box) continue;
      marks.push({ number, box: { ...box, x: box.x - origin.x, y: box.y - origin.y } });
      drawn += 1;
    }
    annotations.push({ number, selector, ...(label === undefined ? {} : { label }), drawn });
  }
  bytes = drawMarks(bytes, marks, scale);
  return { bytes, masked, annotations };
}

// Writes a PNG where the caller asked. It replaces only another PNG, and only when told to.
export async function saveCapture(bytes, saveAs, overwrite = false) {
  assertApi(path.isAbsolute(saveAs) && /\.png$/i.test(saveAs), "INVALID_ARGUMENT", "saveAs must be an absolute path ending in .png");
  const file = path.resolve(saveAs);
  await fs.mkdir(path.dirname(file), { recursive: true });
  const existing = await fs.lstat(file).catch(() => null);
  if (existing) {
    assertApi(overwrite, "FILE_EXISTS", "A file is already there; pass overwrite: true to replace it", { saveAs: file });
    const head = existing.isFile() ? (await fs.readFile(file)).subarray(0, PNG_SIGNATURE.length) : null;
    assertApi(head?.equals(PNG_SIGNATURE), "INVALID_ARGUMENT", "saveAs only replaces a PNG file", { saveAs: file });
    await fs.rm(file);
  }
  try {
    await fs.writeFile(file, bytes, { flag: "wx" });
  } catch (error) {
    throw new BrowserApiError("CAPTURE_FAILED", `Could not save the capture (${error.code ?? "error"})`, { saveAs: file });
  }
  return file;
}
