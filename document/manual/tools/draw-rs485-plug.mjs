// RS-485 3핀 플러그의 등각 투상 선화를 그린다 (사진을 보고 그린 개념도, 치수는 실측이 아님).
// 사용: node draw-rs485-plug.mjs  →  ../assets/rs485-plug-iso.svg
import { writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const S = 22, c = Math.cos(Math.PI / 6), s = 0.5;
const P = (x, y, z) => [(c * (x - y)) * S, (s * (x + y) - z) * S];
const pts = (a) => a.map((p) => P(...p).map((v) => v.toFixed(1)).join(",")).join(" ");
const poly = (a, extra = "") => `<polygon points="${pts(a)}" ${extra}/>`;
const line = (a, extra = "") => `<polyline points="${pts(a)}" fill="none" ${extra}/>`;
// 보이는 세 면(윗면, x 최대면, y 최대면)만 그리는 상자
const box = (x0, x1, y0, y1, z0, z1) =>
  poly([[x0, y0, z1], [x1, y0, z1], [x1, y1, z1], [x0, y1, z1]]) +
  poly([[x1, y0, z0], [x1, y1, z0], [x1, y1, z1], [x1, y0, z1]]) +
  poly([[x0, y1, z0], [x1, y1, z0], [x1, y1, z1], [x0, y1, z1]]);

const PITCH = 2.5, W = 8.7, D = 6.6, H = 4.6, N = 3;
const cx = (i) => 0.6 + PITCH * i + PITCH / 2;
let o = "";

// 전선 (뒤쪽 y<0 방향으로 나간다)
for (let i = 0; i < N; i++) {
  const a = P(cx(i), 0.2, H / 2), b = P(cx(i), -8, H / 2), b2 = P(cx(i), -8.3, H / 2);
  o += `<line x1="${a[0]}" y1="${a[1]}" x2="${b[0].toFixed(1)}" y2="${b[1].toFixed(1)}" stroke="#000" stroke-width="${1.15 * S + 2.6}"/>`;
  o += `<line x1="${a[0]}" y1="${a[1]}" x2="${b2[0].toFixed(1)}" y2="${b2[1].toFixed(1)}" stroke="#fff" stroke-width="${1.15 * S}"/>`;
}
o += `<g fill="#fff" stroke="#000" stroke-width="1.3" stroke-linejoin="round" stroke-linecap="round">`;
// 몸체
o += box(0, W, 0, D, 0, H);
// 윗면의 걸림 턱 (전선 쪽)
o += box(-0.45, W + 0.45, 0.9, 2.3, H - 1.5, H + 0.55);
// 윗면의 접점 창
for (let i = 0; i < N; i++) o += poly([[cx(i) - 0.45, 3.6, H], [cx(i) + 0.45, 3.6, H], [cx(i) + 0.45, 5.2, H], [cx(i) - 0.45, 5.2, H]]);
// 삽입면의 핀 구멍과 안쪽 단자
for (let i = 0; i < N; i++) {
  const x0 = cx(i) - 0.95, x1 = cx(i) + 0.95, z0 = 0.9, z1 = 3.5;
  o += poly([[x0, D, z0], [x1, D, z0], [x1, D, z1], [x0, D, z1]]);
  o += poly([[cx(i) - 0.3, D, 1.5], [cx(i) + 0.3, D, 1.5], [cx(i) + 0.3, D, 2.9], [cx(i) - 0.3, D, 2.9]], 'fill="#000"');
}
// 삽입면 아래쪽의 키 홈
o += line([[0.6, D, 0], [0.6, D, 0.45], [W - 0.6, D, 0.45], [W - 0.6, D, 0]]);
o += `</g>`;
// 핀 이름: 지시선과 글자
const NAMES = ["+", "−", "SG"];
o += `<g font-family="Malgun Gothic, Arial, sans-serif" font-size="17" font-weight="700" fill="#0e2238" text-anchor="middle">`;
for (let i = 0; i < N; i++) {
  const a = P(cx(i), D, 0.9), b = P(cx(i), D + 3.2, 0.9 - 1.6);
  o += `<line x1="${a[0].toFixed(1)}" y1="${a[1].toFixed(1)}" x2="${b[0].toFixed(1)}" y2="${b[1].toFixed(1)}" stroke="#1463c4" stroke-width="1.3"/>`;
  o += `<text x="${(b[0] - 6).toFixed(1)}" y="${(b[1] + 19).toFixed(1)}">${NAMES[i]}</text>`;
}
o += `</g>`;

const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="-215 -150 520 385">\n${o}\n</svg>\n`;
writeFileSync(join(dirname(fileURLToPath(import.meta.url)), "..", "assets", "rs485-plug-iso.svg"), svg);
