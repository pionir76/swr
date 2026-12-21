// 매뉴얼 빌드: src/*.md → out/SWR100_manual.html → out/SWR100_manual.pdf
// 사용: node build.mjs            전체 (표지·목차 포함) → out/SWR100_manual.pdf
//       node build.mjs 08         한 장만 (파일 이름이 08로 시작) → out/chapters/08-....pdf
//       node build.mjs 08 12      여러 장을 한 파일로
//       node build.mjs --html     HTML만
//       node build.mjs --shots 1,5  검토용으로 해당 쪽을 out/preview/pNNN.png로 저장
// 쪽 나눔, 머리말·꼬리말, 목차 쪽 번호는 paged.js(assets/vendor)가 브라우저 안에서 처리한다.
import { readFileSync, writeFileSync, readdirSync, existsSync, mkdirSync, rmSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { spawn } from "node:child_process";
import { tmpdir } from "node:os";
import { marked } from "marked";

const here = dirname(fileURLToPath(import.meta.url));
const root = join(here, "..");
const srcDir = join(root, "src");
const outDir = join(root, "out");
mkdirSync(outDir, { recursive: true });

const meta = JSON.parse(readFileSync(join(srcDir, "meta.json"), "utf8"));
const esc = (s) => String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");

const CALLOUTS = { "참고": "note", "알아 두기": "tip", "주의": "caution", "경고": "warning", "자료 필요": "todo" };

let headingSeq = 0;
const toc = [];
const warnings = [];

function convert(md, file) {
  let html = marked.parse(md, { gfm: true });

  // 그림: 문단에 그림 하나만 있으면 figure로. title에 "w60"처럼 쓰면 너비 60%.
  html = html.replace(/<p><img src="([^"]+)" alt="([^"]*)"(?: title="([^"]*)")?\s*\/?><\/p>/g, (_, src, alt, title) => {
    const cls = title ? ` ${title}` : "";
    const path = /^(https?:|\.\.\/)/.test(src) ? src : `../assets/${src}`;
    if (!/^https?:/.test(src) && !existsSync(join(outDir, path))) warnings.push(`${file}: 그림 없음 ${src}`);
    return `<figure class="fig${cls}"><img src="${path}" alt="${alt}"><figcaption>${alt}</figcaption></figure>`;
  });

  // 강조 상자: > **참고** ...
  html = html.replace(/<blockquote>\s*<p><strong>([^<]+)<\/strong>\s*(?:<br\s*\/?>)?\s*/g, (m, label) => {
    const kind = CALLOUTS[label.trim()];
    if (!kind) return m;
    return `<blockquote class="callout ${kind}"><div class="callout-title">${label.trim()}</div><p>`;
  });
  html = html.replace(/<p>\s*<\/p>/g, "");

  // 표를 감싸 가로 폭과 쪽 나눔을 다룬다
  html = html.replace(/<table>/g, '<div class="table-wrap"><table>').replace(/<\/table>/g, "</table></div>");

  // 제목: 번호와 id, 목차
  let chapterKey = "";
  let figNo = 0;
  html = html.replace(/<h([123])>([\s\S]*?)<\/h\1>/g, (_, lv, inner) => {
    const text = inner.replace(/<[^>]+>/g, "").trim();
    const id = `h${++headingSeq}`;
    if (lv === "1") {
      let m, kind = "front", no = "", title = text;
      if ((m = text.match(/^(\d+)\.\s*(.+)$/))) { kind = "chapter"; no = m[1]; title = m[2]; chapterKey = no; }
      else if ((m = text.match(/^부록\s*([A-Z])\.\s*(.+)$/))) { kind = "appendix"; no = m[1]; title = m[2]; chapterKey = no; }
      else chapterKey = "";
      figNo = 0;
      toc.push({ lv: 1, id, text, kind, no, title });
      const label = kind === "chapter" ? `<span class="ch-label">CHAPTER</span><span class="ch-no">${no.padStart(2, "0")}</span>`
        : kind === "appendix" ? `<span class="ch-label">APPENDIX</span><span class="ch-no">${no}</span>` : "";
      return `<h1 id="${id}" class="${kind}">${label}<span class="ch-title">${esc(title)}</span></h1><div class="running-title">${esc(text)}</div>`;
    }
    if (lv === "2") toc.push({ lv: 2, id, text });
    return `<h${lv} id="${id}">${inner}</h${lv}>`;
  });

  // 그림 번호 (장마다 다시 셈). 제목 처리 뒤라 chapterKey는 파일의 장 번호.
  html = html.replace(/<figcaption>([\s\S]*?)<\/figcaption>/g, (_, cap) =>
    `<figcaption><b>그림 ${chapterKey ? chapterKey + "-" : ""}${++figNo}</b> ${cap}</figcaption>`);

  return `<section class="doc-section" data-src="${file}">\n${html}\n</section>`;
}

const only = process.argv.slice(2).filter((a, i, arr) => /^\d\d$/.test(a) && arr[i - 1] !== "--shots");
const files = readdirSync(srcDir).filter((f) => f.endsWith(".md")).sort()
  .filter((f) => !only.length || only.some((p) => f.startsWith(p)));
if (!files.length) throw new Error("해당하는 장 파일이 없습니다: " + only.join(", "));
const partial = only.length > 0;
const outName = partial ? files.map((f) => f.replace(/\.md$/, "")).join("+") : "SWR100_manual";
const targetDir = partial ? join(outDir, "chapters") : outDir;
mkdirSync(targetDir, { recursive: true });
const body = files.map((f) => convert(readFileSync(join(srcDir, f), "utf8"), f)).join("\n");

const tocHtml = toc.map((t) => t.lv === 1
  ? `<li class="toc-1 toc-${t.kind}"><a href="#${t.id}"><span class="toc-text">${t.kind === "front" ? esc(t.text)
      : `<span class="toc-no">${t.kind === "appendix" ? "부록 " + t.no : t.no}</span>${esc(t.title)}`}</span></a></li>`
  : `<li class="toc-2"><a href="#${t.id}"><span class="toc-text">${esc(t.text)}</span></a></li>`).join("\n");

const revRows = meta.revisions.map((r) =>
  `<tr><td>${esc(r.version)}</td><td>${esc(r.date)}</td><td>${esc(r.note)}</td></tr>`).join("");

let html = `<!doctype html>
<html lang="ko">
<head>
<meta charset="utf-8">
<title>${esc(meta.product)} ${esc(meta.title)} ${esc(meta.version)}</title>
<link rel="stylesheet" href="../assets/style.css">
<script>window.PagedConfig = { auto: true, after: () => { window.__pagedDone = true; } };</script>
<script src="../assets/vendor/paged.polyfill.js"></script>
</head>
<body>
${partial ? "" : `
<section class="cover">
  <div class="cover-top"><span class="cover-brand">${esc(meta.company)}</span><span class="cover-kind">${esc(meta.kind)}</span></div>
  <div class="cover-img"><img src="../assets/${esc(meta.coverImage)}" alt=""></div>
  <div class="cover-title">
    <div class="cover-product">${esc(meta.product)}</div>
    <div class="cover-sub">${esc(meta.subtitle)}</div>
    <div class="cover-doc">${esc(meta.title)}</div>
  </div>
  <div class="cover-meta">
    <span>문서 버전 ${esc(meta.version)}</span><span>${esc(meta.date)}</span><span>적용 펌웨어 ${esc(meta.firmware)}</span>
  </div>
</section>

<section class="front-page">
  <div class="footer-doc">${esc(meta.product)} ${esc(meta.title)}</div>
  <h1 class="plain">개정 이력</h1>
  <table class="rev"><thead><tr><th>버전</th><th>날짜</th><th>내용</th></tr></thead><tbody>${revRows}</tbody></table>
  <div class="notice">
    <p>이 설명서의 내용은 제품의 성능 개선을 위해 예고 없이 바뀔 수 있습니다.</p>
    <p>설명서의 그림과 화면은 설명을 위한 것으로, 실제 제품이나 화면과 다를 수 있습니다.</p>
    <p>${esc(meta.copyright)}</p>
  </div>
</section>

<section class="toc-page">
  <h1 class="plain">목차</h1>
  <ol class="toc">
${tocHtml}
  </ol>
</section>
`}
${body}
</body>
</html>
`;

if (partial) html = html.replaceAll("../assets/", "../../assets/")
  .replace(/(<section class="doc-section"[^>]*>)/, `$1<div class="footer-doc">${esc(meta.product)} ${esc(meta.title)} · 장별 검토본</div>`)
  .replace(/<h1 id="([^"]+)" class="/, `<h1 id="$1" class="no-break `);  // 첫 장 제목 앞에서 쪽을 넘기지 않는다
const htmlPath = join(targetDir, outName + ".html");
writeFileSync(htmlPath, html);
console.log(`HTML: ${files.length}개 파일, 제목 ${toc.length}개, ${Math.round(html.length / 1024)} KB`);
for (const w of warnings) console.log("  ! " + w);
if (process.argv.includes("--html")) process.exit(0);

// ── PDF: 헤드리스 Chrome에서 paged.js가 끝나기를 기다렸다가 인쇄 ─────────────
const chrome = ["C:/Program Files/Google/Chrome/Application/chrome.exe",
  "C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe",
  "/usr/bin/google-chrome", "/usr/bin/chromium"].find(existsSync);
if (!chrome) throw new Error("Chrome 또는 Edge를 찾을 수 없습니다");
const PORT = 9334;
const profile = join(tmpdir(), "swr-manual-build-profile");
const proc = spawn(chrome, ["--headless=new", `--remote-debugging-port=${PORT}`, `--user-data-dir=${profile}`,
  "--allow-file-access-from-files", "about:blank"], { stdio: "ignore" });
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let ws, seq = 0;
const pending = new Map();
const send = (method, params = {}) => { const id = ++seq; ws.send(JSON.stringify({ id, method, params }));
  return new Promise((res, rej) => pending.set(id, { res, rej })); };
try {
  let url;
  for (let i = 0; i < 50 && !url; i++) {
    try { url = (await (await fetch(`http://127.0.0.1:${PORT}/json`)).json()).find((t) => t.type === "page")?.webSocketDebuggerUrl; }
    catch { /* 시작 중 */ }
    if (!url) await sleep(200);
  }
  ws = new WebSocket(url);
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  ws.onmessage = (e) => { const m = JSON.parse(e.data); const p = pending.get(m.id); if (!p) return;
    pending.delete(m.id); m.error ? p.rej(new Error(m.error.message)) : p.res(m.result); };
  await send("Page.enable");
  await send("Page.navigate", { url: pathToFileURL(htmlPath).href });
  let pages = 0;
  for (let i = 0; i < 600; i++) {
    await sleep(500);
    const r = await send("Runtime.evaluate", { returnByValue: true,
      expression: "window.__pagedDone ? document.querySelectorAll('.pagedjs_page').length : 0" });
    if (r.result.value) { pages = r.result.value; break; }
  }
  if (!pages) throw new Error("paged.js가 끝나지 않았습니다");
  // --figs : 그림이 몇 쪽에 있는지 출력 (검토용)
  if (process.argv.includes("--figs")) {
    const f = await send("Runtime.evaluate", { returnByValue: true, expression:
      `[...document.querySelectorAll(".pagedjs_page")].map((p, i) => [...p.querySelectorAll("figure img")]
        .map((m) => (i + 1) + " " + m.getAttribute("src").split("/").pop())).flat().join(", ")` });
    console.log(f.result.value);
  }
  // --shots 1,5,12 : 검토용으로 해당 쪽을 out/preview/pNNN.png로 저장
  const si = process.argv.indexOf("--shots");
  if (si > 0) {
    const pv = join(outDir, "preview");
    mkdirSync(pv, { recursive: true });
    for (const n of process.argv[si + 1].split(",").map(Number)) {
      const r = await send("Runtime.evaluate", { returnByValue: true, expression:
        `(() => { const p = document.querySelectorAll('.pagedjs_page')[${n - 1}]; if (!p) return null;
          const r = p.getBoundingClientRect(); return { x: r.x + scrollX, y: r.y + scrollY, width: r.width, height: r.height }; })()` });
      if (!r.result.value) continue;
      const img = await send("Page.captureScreenshot", { format: "png", captureBeyondViewport: true,
        clip: { ...r.result.value, scale: 1 } });
      writeFileSync(join(pv, `p${String(n).padStart(3, "0")}.png`), Buffer.from(img.data, "base64"));
    }
  }
  const { data } = await send("Page.printToPDF", { printBackground: true, preferCSSPageSize: true,
    marginTop: 0, marginBottom: 0, marginLeft: 0, marginRight: 0 });
  const pdfPath = join(targetDir, outName + ".pdf");
  writeFileSync(pdfPath, Buffer.from(data, "base64"));
  console.log(`PDF: ${outName}.pdf ${pages}쪽, ${(data.length * 0.75 / 1048576).toFixed(1)} MB`);
} finally {
  try { ws?.close(); } catch { /* 무시 */ }
  proc.kill();
  await sleep(400);
  try { rmSync(profile, { recursive: true, force: true }); } catch { /* 무시 */ }
}
