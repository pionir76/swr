// 복원 절차의 화면을 캡처한다 (매뉴얼 15.2절). 장치의 설정을 실제로 백업한 뒤 그 파일로 복원한다.
// 사용: node capture-restore.mjs <백업 파일을 둘 폴더> [기기 주소] [사용자] [비밀번호]
// 순서: 백업 내려받기 → 폴링 정지 → 파일 올림(검증 결과 캡처) → 복원 적용(진행 창 캡처) → 재시작 대기 → 폴링 원래대로
// 결과: ../assets/screens/mnt-restore-preview.png, mnt-restore-progress.png
// 주의: 장치가 재시작하고 모든 사용자가 로그아웃된다. 백업 파일에는 계정 정보가 있으므로 저장소 밖에 둔다.
import { spawn } from "node:child_process";
import { mkdirSync, writeFileSync, existsSync, rmSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { tmpdir } from "node:os";
import { MASK } from "./screens.mjs";

const BACKUP_DIR = process.argv[2];
if (!BACKUP_DIR) throw new Error("백업 파일을 둘 폴더를 지정하십시오");
const BASE = process.argv[3] || "http://192.168.0.150";
const USER = process.argv[4] || "admin";
const PASS = process.argv[5] || "admin";
const WIDTH = 1366, HEIGHT = 1800, SCALE = 1.5, PORT = 9334;

const here = dirname(fileURLToPath(import.meta.url));
const outDir = join(here, "..", "assets", "screens");
mkdirSync(BACKUP_DIR, { recursive: true });

const chrome = ["C:/Program Files/Google/Chrome/Application/chrome.exe",
  "C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe",
  "/usr/bin/google-chrome", "/usr/bin/chromium"].find(existsSync);
if (!chrome) throw new Error("Chrome 또는 Edge를 찾을 수 없습니다");
const profile = join(tmpdir(), "swr-manual-restore-profile");
const proc = spawn(chrome, ["--headless=new", `--remote-debugging-port=${PORT}`, `--user-data-dir=${profile}`,
  `--window-size=${WIDTH},${HEIGHT}`, "--hide-scrollbars", "--lang=ko-KR", "about:blank"], { stdio: "ignore" });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let ws, seq = 0, acceptDialogs = false;
const pending = new Map();
const send = (method, params = {}) => { const id = ++seq; ws.send(JSON.stringify({ id, method, params }));
  return new Promise((resolve, reject) => pending.set(id, { resolve, reject })); };
async function evaluate(expression) {
  const r = await send("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || "evaluate 실패");
  return r.result.value;
}
const api = (path, method = "GET") => evaluate(`fetch(${JSON.stringify(path)}, { method: ${JSON.stringify(method)},
  headers: { "Content-Type": "application/json", Authorization: "Bearer " + localStorage.getItem("smartroute_token") },
  ${method === "POST" ? 'body: "{}"' : ""} }).then(async (r) => ({ status: r.status, body: await r.json().catch(() => null) }))`);

async function login() {
  await send("Page.navigate", { url: `${BASE}/login.html` });
  await sleep(1500);
  await evaluate(`(async () => {
    const r = await fetch("/api/login", { method: "POST", headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ username: ${JSON.stringify(USER)}, password: ${JSON.stringify(PASS)} }) });
    if (!r.ok) throw new Error("로그인 실패 " + r.status);
    localStorage.setItem("smartroute_token", (await r.json()).token);
    localStorage.setItem("smartroute_username", ${JSON.stringify(USER)});
  })()`);
}

const MASK_JS = `((pairs) => { const w = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
  for (let n = w.nextNode(); n; n = w.nextNode()) for (const [a, b] of pairs)
    if (n.nodeValue.includes(a)) n.nodeValue = n.nodeValue.split(a).join(b); })(${JSON.stringify(MASK)})`;

async function shot(name, sel) {
  await evaluate(MASK_JS);
  const r = await evaluate(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null;
    e.scrollIntoView({ block: "center" }); const r = e.getBoundingClientRect();
    return { x: r.x, y: r.y, width: r.width, height: r.height, text: e.innerText }; })()`);
  if (!r) { console.log(`  ! ${name}: ${sel} 없음`); return; }
  const pad = 8;
  const { data } = await send("Page.captureScreenshot", { format: "png",
    clip: { x: Math.max(0, r.x - pad), y: Math.max(0, r.y - pad), width: r.width + pad * 2, height: r.height + pad * 2, scale: 1 } });
  writeFileSync(join(outDir, `${name}.png`), Buffer.from(data, "base64"));
  writeFileSync(join(outDir, `${name}.txt`), r.text.replace(/\n{3,}/g, "\n\n"));
  console.log(`${name}: ${Math.round(data.length * 0.75 / 1024)} KB\n${r.text.replace(/\n+/g, " / ")}`);
}

try {
  for (let i = 0; i < 50 && !ws; i++) {
    try {
      const page = (await (await fetch(`http://127.0.0.1:${PORT}/json`)).json()).find((t) => t.type === "page");
      if (page) ws = new WebSocket(page.webSocketDebuggerUrl);
    } catch { await sleep(200); }
  }
  await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    if (m.method === "Page.javascriptDialogOpening") {
      console.log(`  경고창(${m.params.type}, ${acceptDialogs ? "확인" : "취소"}): ${m.params.message.replace(/\n/g, " ")}`);
      send("Page.handleJavaScriptDialog", { accept: acceptDialogs }).catch(() => {});
      return;
    }
    const p = pending.get(m.id);
    if (!p) return;
    pending.delete(m.id);
    m.error ? p.reject(new Error(m.error.message)) : p.resolve(m.result);
  };
  await send("Page.enable");
  await send("DOM.enable");
  await send("Emulation.setDeviceMetricsOverride", { width: WIDTH, height: HEIGHT, deviceScaleFactor: SCALE, mobile: false });

  await login();
  const before = await api("/api/polling/status");
  console.log("폴링(시작 전):", JSON.stringify(before.body));

  // 1) 백업
  const bk = await evaluate(`fetch("/api/maintenance/backup", { headers: { Authorization: "Bearer " + localStorage.getItem("smartroute_token") } })
    .then(async (r) => { if (!r.ok) throw new Error("백업 실패 " + r.status);
      const cd = r.headers.get("Content-Disposition") || ""; const b = new Uint8Array(await r.arrayBuffer());
      let s = ""; for (let i = 0; i < b.length; i += 8192) s += String.fromCharCode(...b.subarray(i, i + 8192));
      return { name: (cd.match(/filename="?([^";]+)/) || [])[1] || "swr_backup.zip", data: btoa(s) }; })`);
  const backupPath = resolve(BACKUP_DIR, bk.name);
  writeFileSync(backupPath, Buffer.from(bk.data, "base64"));
  console.log(`백업 저장: ${backupPath} (${Buffer.from(bk.data, "base64").length} bytes)`);

  // 2) 폴링 정지
  if (before.body?.running) console.log("폴링 정지:", JSON.stringify(await api("/api/polling/stop", "POST")));

  // 3) 파일 올림 → 검증 결과
  await send("Page.navigate", { url: `${BASE}/index.html#settings-maintenance` });
  await sleep(3500);
  const { root } = await send("DOM.getDocument");
  const { nodeId } = await send("DOM.querySelector", { nodeId: root.nodeId, selector: "#restoreFileInput" });
  await send("DOM.setFileInputFiles", { nodeId, files: [backupPath] });
  await sleep(3000);
  await shot("mnt-restore-preview", "[data-tab=settings-maintenance] .maintenance-param-card:not(#fwCard)");

  // 4) 복원 적용 → 진행 창
  acceptDialogs = true;
  await evaluate(`document.querySelector("#restoreApplyBtn").click()`);
  await sleep(1500);
  await shot("mnt-restore-progress-1", "#frProgressModal .modal-card");
  await sleep(3500);
  await shot("mnt-restore-progress", "#frProgressModal .modal-card");
  acceptDialogs = false;

  // 5) 재시작이 끝나 로그인 화면으로 갈 때까지 기다린다
  let last = "";
  for (let i = 0; i < 90; i++) {
    await sleep(2000);
    const st = await evaluate(`location.pathname + " | " + (document.querySelector("#frProgressMsg")?.textContent || "")`).catch(() => "(이동 중)");
    if (st !== last) console.log("  ", st);
    last = st;
    if (st.startsWith("/login.html")) break;
  }

  // 6) 폴링을 원래대로
  await sleep(2000);
  await login();
  let after = await api("/api/polling/status");
  console.log("폴링(복원 후):", JSON.stringify(after.body));
  if (before.body?.running && !after.body?.running) {
    console.log("폴링 시작:", JSON.stringify(await api("/api/polling/start", "POST")));
    after = await api("/api/polling/status");
    console.log("폴링(최종):", JSON.stringify(after.body));
  }
  await api("/api/logout", "POST");
} finally {
  try { ws?.close(); } catch { /* 무시 */ }
  proc.kill();
  await sleep(500);
  try { rmSync(profile, { recursive: true, force: true }); } catch { /* 무시 */ }
}
