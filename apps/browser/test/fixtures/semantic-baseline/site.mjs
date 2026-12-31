// SPDX-License-Identifier: MPL-2.0
import http from "node:http";

export const VIEWPORT = { width: 800, height: 600 };
export const SEED = 247;
export const ORDER_KEY = "B-247";
export const ORDER_VALUE = "Đã duyệt 🧪";
export const SAVED_ORDER = `Saved ${ORDER_KEY}: ${ORDER_VALUE}`;

const head = `<!doctype html><meta charset="utf-8"><title>Semantic baseline</title>
<style>
  body { font: 16px sans-serif; margin: 16px; }
  th, td { padding: 3px 8px; }
  [hidden] { display: none !important; }
</style>`;

function orders() {
  const rows = Array.from({ length: 250 }, (_, index) => {
    const number = index + 1;
    const key = `B-${number}`;
    const name = ["An", "Bình", "Châu"][(number + SEED) % 3];
    const button = key === ORDER_KEY ? `Edit ${key}` : "Edit order";
    return `<tr data-key="${key}" data-band="${number >= 241 ? "tail" : "main"}">
      <td>${key}</td><td>${name}</td><td data-note>Review</td>
      <td><button>${button}</button></td></tr>`;
  }).join("");
  return `${head}
    <dialog aria-label="Order editor"><form id="editor">
      <label>New note <input name="note" required></label><button>Save order</button>
    </form></dialog>
    <p id="edit-status" role="status">Waiting for edit</p>
    <table id="orders"><thead><tr><th>Key</th><th>Name</th><th>Note</th><th>Action</th></tr></thead>
    <tbody>${rows}</tbody></table>
    <script>
      const dialog = document.querySelector("dialog");
      const editor = document.querySelector("#editor");
      let selected;
      document.querySelector("tbody").addEventListener("click", (event) => {
        if (event.target.tagName !== "BUTTON") return;
        selected = event.target.closest("tr");
        editor.reset();
        dialog.showModal();
      });
      editor.addEventListener("submit", (event) => {
        event.preventDefault();
        selected.querySelector("[data-note]").textContent = editor.elements.note.value;
        document.querySelector("#edit-status").textContent =
          "Saved " + selected.dataset.key + ": " + editor.elements.note.value;
        dialog.close();
        window.scrollTo(0, 0);
      });
    </script>`;
}

const dynamic = `${head}
  <main id="board">
    <button id="next">Next change</button>
    <h2 id="step">Step 0</h2>
    <section aria-label="Items"><div id="items"><button>Item A</button><button>Item B</button><button>Item C</button></div></section>
  </main>
  <script>
    const items = document.querySelector("#items");
    let step = 0;
    document.querySelector("#next").addEventListener("click", () => {
      step++;
      switch (step % 4) {
        case 1: {
          const item = document.createElement("button");
          item.textContent = "Item " + step;
          items.prepend(item);
          break;
        }
        case 2: items.lastElementChild.remove(); break;
        case 3: items.append(items.firstElementChild); break;
        case 0: history.pushState({}, "", "?step=" + step); break;
      }
      document.querySelector("#step").textContent = "Step " + step;
    });
  </script>`;

// Independent expectations for all 20 observations. The fixture script does not read these.
export const EXPECTED_ITEMS = [
  "A B C", "1 A B C", "1 A B", "A B 1", "A B 1",
  "5 A B 1", "5 A B", "A B 5", "A B 5",
  "9 A B 5", "9 A B", "A B 9", "A B 9",
  "13 A B 9", "13 A B", "A B 13", "A B 13",
  "17 A B 13", "17 A B", "A B 17", "A B 17",
];

const form = `${head}
  <main><h1>Form mẫu 🧪</h1>
  <form id="demo-form">
    <label>Order name <input type="text"></label>
    <label><input type="checkbox"> Ready</label>
    <label>Priority <select><option>Low</option><option>High</option></select></label>
    <button>Submit order</button>
  </form>
  <table id="fixture-cell"><tr><th>Item</th><th>Quantity</th></tr>
    <tr><td>Apple</td><td><input aria-label="Quantity value"></td></tr></table>
  <p id="form-status">Pending</p><p>snapshot-999:n48 is fixture text.</p></main>
  <script>
    document.querySelector("form").addEventListener("submit", (event) => {
      event.preventDefault();
      document.querySelector("#form-status").textContent = "Form applied";
    });
  </script>`;

const virtual = `${head}
  <section aria-label="Virtual list"><button id="next-range">Next range</button><ol id="range"></ol></section>
  <script>
    let start = 1;
    function show() {
      document.querySelector("#range").replaceChildren(...Array.from({length: 12}, (_, index) => {
        const row = document.createElement("li");
        row.textContent = "Virtual item " + (start + index);
        return row;
      }));
    }
    document.querySelector("#next-range").onclick = () => { start += 12; show(); };
    show();
  </script>
  <div style="height: 1800px"></div>`;

const logs = `${head}<main><h1>Diagnostic fixtures</h1><p id="requests">Loading</p></main>
  <script>
    for (let i = 0; i < 16; i++) console.info("message " + i + " " + "dữ liệu 🧪 ".repeat(100));
    console.warn("warning one"); console.warn("warning two"); console.warn("warning three");
    Promise.all([1, 2, 3].map((id) => fetch("/data/" + id).then((response) => response.text())))
      .then(() => { document.querySelector("#requests").textContent = "Requests complete"; });
  </script>`;

export async function startSite() {
  const pages = new Map([["/orders", orders()], ["/board", dynamic], ["/form", form],
    ["/virtual", virtual], ["/logs", logs]]);
  const server = http.createServer((request, response) => {
    const pathname = new URL(request.url, "http://127.0.0.1").pathname;
    if (pages.has(pathname)) {
      response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
      response.end(pages.get(pathname));
    } else if (pathname === "/sign-in") {
      response.writeHead(200, { "set-cookie": "baseline_fixture=synthetic; Path=/; HttpOnly" });
      response.end("synthetic response body");
    } else if (/^\/data\/[123]$/.test(pathname)) {
      response.end("fixture data");
    } else {
      response.writeHead(204).end();
    }
  });
  await new Promise((resolve, reject) => {
    server.once("error", reject);
    server.listen(0, "127.0.0.1", resolve);
  });
  return {
    origin: `http://127.0.0.1:${server.address().port}`,
    close: () => new Promise((resolve, reject) => server.close((error) => error ? reject(error) : resolve())),
  };
}
