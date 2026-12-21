// 장치 웹 화면을 헤드리스 Chrome으로 캡처한다 (매뉴얼용).
// 사용: node capture.mjs [기기 주소] [사용자] [비밀번호]
//   ONLY=devices,users-add node capture.mjs   일부 화면만
//   PROBE=1 node capture.mjs                  단계마다 떠 있는 창의 클래스 이름을 출력 (선택자 찾기용)
// 결과: ../assets/screens/<화면>.png, <화면>.txt (화면에 보이는 글자)
// Node 22 이상 필요 (내장 WebSocket, fetch). 추가 패키지 없음.
import { spawn } from "node:child_process";
import { mkdirSync, writeFileSync, existsSync, rmSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { tmpdir } from "node:os";
import { SCREENS, MASK } from "./screens.mjs";

const BASE = process.argv[2] || "http://192.168.0.150";
const USER = process.argv[3] || "admin";
const PASS = process.argv[4] || "admin";
// 화면 크기는 환경 변수로 바꿀 수 있다: W=1920 H=1080 SCALE=1 SUFFIX=-1920 node capture.mjs
const WIDTH = +process.env.W || 1366, HEIGHT = +process.env.H || 900, SCALE = +process.env.SCALE || 1.5, PORT = 9333;
const SUFFIX = process.env.SUFFIX || "";
const PROBE = !!process.env.PROBE;

const here = dirname(fileURLToPath(import.meta.url));
const outDir = join(here, "..", "assets", "screens");
mkdirSync(outDir, { recursive: true });

const chromePaths = [
  "C:/Program Files/Google/Chrome/Application/chrome.exe",
  "C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe",
  "/usr/bin/google-chrome", "/usr/bin/chromium",
];
const chrome = chromePaths.find(existsSync);
if (!chrome) throw new Error("Chrome 또는 Edge를 찾을 수 없습니다");

const profile = join(tmpdir(), "swr-manual-capture-profile");
const proc = spawn(chrome, [
  "--headless=new", `--remote-debugging-port=${PORT}`, `--user-data-dir=${profile}`,
  `--window-size=${WIDTH},${HEIGHT}`, "--hide-scrollbars", "--lang=ko-KR", "about:blank",
], { stdio: "ignore" });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function connect() {
  for (let i = 0; i < 50; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${PORT}/json`)).json();
      const page = list.find((t) => t.type === "page");
      if (page) return page.webSocketDebuggerUrl;
    } catch { /* 아직 시작 중 */ }
    await sleep(200);
  }
  throw new Error("Chrome에 연결할 수 없습니다");
}

let ws, seq = 0;
const pending = new Map();
function send(method, params = {}) {
  const id = ++seq;
  ws.send(JSON.stringify({ id, method, params }));
  return new Promise((resolve, reject) => pending.set(id, { resolve, reject }));
}
async function evaluate(expression) {
  const r = await send("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || "evaluate 실패");
  return r.result.value;
}

// 페이지 안에서 쓰는 도우미
const HELPERS = `
window.__vis = (e) => { const r = e.getBoundingClientRect(); const s = getComputedStyle(e);
  return r.width > 0 && r.height > 0 && s.visibility !== "hidden" && s.display !== "none" && s.opacity !== "0"; };
window.__norm = (t) => (t || "").replace(/\\s+/g, " ").trim();
// 글자로 요소를 찾아 누른다. 왼쪽 메뉴는 빼고, 가장 작은 요소를 고른다.
window.__clickText = (text, nth) => {
  const all = [...document.querySelectorAll("button, a, [role=tab], li, td, th, span, label, div")];
  const hit = all.filter((e) => __vis(e) && !e.closest("aside, nav, .sidebar") &&
    (__norm(e.innerText) === text || (e.tagName === "BUTTON" && __norm(e.innerText).includes(text))));
  hit.sort((a, b) => a.getBoundingClientRect().width * a.getBoundingClientRect().height -
                     b.getBoundingClientRect().width * b.getBoundingClientRect().height);
  const leafs = hit.filter((e) => !hit.some((o) => o !== e && e.contains(o)));
  const el = leafs[nth || 0];
  if (!el) return false;
  el.scrollIntoView({ block: "center" });
  el.click();
  return true;
};
window.__rect = (sel) => { const e = [...document.querySelectorAll(sel)].find(__vis); if (!e) return null;
  const r = e.getBoundingClientRect(); return { x: r.x, y: r.y, width: r.width, height: r.height }; };
window.__mask = (pairs) => { const w = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
  for (let n = w.nextNode(); n; n = w.nextNode()) for (const [a, b] of pairs)
    if (n.nodeValue.includes(a)) n.nodeValue = n.nodeValue.split(a).join(b);
  for (const i of document.querySelectorAll("input, textarea")) for (const [a, b] of pairs)
    if (i.value && i.value.includes(a)) i.value = i.value.split(a).join(b); };
window.__probe = () => [...document.querySelectorAll("dialog, [class*=modal], [class*=dialog], [class*=popup], [class*=overlay], [class*=drawer]")]
  .filter(__vis).map((e) => { const r = e.getBoundingClientRect();
    return e.tagName.toLowerCase() + (e.id ? "#" + e.id : "") + "." + [...e.classList].join(".") +
      " " + Math.round(r.width) + "x" + Math.round(r.height); }).join(" | ");
`;

async function shot(s) {
  await evaluate(`__mask(${JSON.stringify(MASK)})`);
  // 전체 화면은 JPEG(용량), 잘라 찍는 창은 PNG(선명도)
  const ext = s.clip ? "png" : "jpg";
  const params = s.clip ? { format: "png" } : { format: "jpeg", quality: 88 };
  let scope = "document.body";
  if (s.clip) {
    const r = await evaluate(`__rect(${JSON.stringify(s.clip)})`);
    if (r) {
      const pad = 8;
      params.clip = { x: Math.max(0, r.x - pad), y: Math.max(0, r.y - pad),
        width: r.width + pad * 2, height: r.height + pad * 2, scale: 1 };
      scope = `[...document.querySelectorAll(${JSON.stringify(s.clip)})].find(__vis)`;
    } else console.log(`  ! ${s.name}: clip 선택자를 찾지 못함 (${s.clip})`);
  }
  const { data } = await send("Page.captureScreenshot", params);
  writeFileSync(join(outDir, `${s.name}${SUFFIX}.${ext}`), Buffer.from(data, "base64"));
  const text = await evaluate(`${scope}.innerText`);
  writeFileSync(join(outDir, `${s.name}${SUFFIX}.txt`), text.replace(/\n{3,}/g, "\n\n"));
  console.log(`${s.name}: ${Math.round(data.length * 0.75 / 1024)} KB, 글자 ${text.length}자`);
}

let token = "";
try {
  ws = new WebSocket(await connect());
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    // 브라우저 경고창(alert, confirm)은 내용을 적고 취소로 닫는다. 두지 않으면 스크립트가 멈춘다.
    if (m.method === "Page.javascriptDialogOpening") {
      console.log(`  ! 경고창(${m.params.type}): ${m.params.message}`);
      send("Page.handleJavaScriptDialog", { accept: false }).catch(() => {});
      return;
    }
    const p = pending.get(m.id);
    if (!p) return;
    pending.delete(m.id);
    m.error ? p.reject(new Error(m.error.message)) : p.resolve(m.result);
  };
  await send("Page.enable");
  await send("Emulation.setDeviceMetricsOverride", { width: WIDTH, height: HEIGHT, deviceScaleFactor: SCALE, mobile: false });

  const only = process.env.ONLY ? process.env.ONLY.split(",") : null;
  const want = (n) => !only || only.includes(n);

  await send("Page.navigate", { url: `${BASE}/login.html` });
  await sleep(1500);
  await evaluate("localStorage.clear()");
  await send("Page.navigate", { url: "about:blank" });
  await send("Page.navigate", { url: `${BASE}/login.html` });
  await sleep(1500);
  await evaluate(HELPERS);
  if (want("login")) await shot({ name: "login" });

  token = await evaluate(`(async () => {
    const r = await fetch("/api/login", { method: "POST", headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ username: ${JSON.stringify(USER)}, password: ${JSON.stringify(PASS)} }) });
    if (!r.ok) throw new Error("로그인 실패 " + r.status);
    const t = (await r.json()).token;
    localStorage.setItem("smartroute_token", t);
    localStorage.setItem("smartroute_username", ${JSON.stringify(USER)});
    return t;
  })()`);

  for (const s of SCREENS) {
    if (!want(s.name)) continue;
    // 화면마다 새로 불러 앞 화면에서 연 창이 남지 않게 한다
    await send("Emulation.setDeviceMetricsOverride", { width: s.width || WIDTH, height: s.height || HEIGHT, deviceScaleFactor: SCALE, mobile: false });
    await send("Page.navigate", { url: "about:blank" });
    await sleep(150);
    await send("Page.navigate", { url: `${BASE}/index.html${s.route}` });
    await sleep(s.wait || 2800);
    await evaluate(HELPERS);
    for (const step of s.steps || []) {
      if (step.sel) {
        const ok = await evaluate(`(() => { const e = [...document.querySelectorAll(${JSON.stringify(step.sel)})].filter(__vis)[${step.nth || 0}];
          if (!e) return false; e.scrollIntoView({ block: "center" }); e.click(); return true; })()`);
        if (!ok) console.log(`  ! ${s.name}: ${step.sel} 선택자를 찾지 못함`);
      } else if (step.click) {
        const ok = await evaluate(`__clickText(${JSON.stringify(step.click)}, ${step.nth || 0})`);
        if (!ok) console.log(`  ! ${s.name}: "${step.click}"을(를) 찾지 못함`);
      } else if (step.js) await evaluate(step.js);
      await sleep(step.wait || 1200);
      if (PROBE) console.log(`  [${s.name}] ${step.click || step.sel || "js"} → ${await evaluate("__probe()")}`);
    }
    await shot(s);
  }
} finally {
  if (token) {
    await evaluate(`fetch("/api/logout", { method: "POST", headers: { "Content-Type": "application/json",
      Authorization: "Bearer ${token}" }, body: "{}" }).then(r => r.status)`).catch(() => {});
  }
  try { ws?.close(); } catch { /* 무시 */ }
  proc.kill();
  await sleep(500);
  try { rmSync(profile, { recursive: true, force: true }); } catch { /* 무시 */ }
}
