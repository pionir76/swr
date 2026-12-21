// 캡처할 화면 목록.
//   route : index.html의 해시
//   steps : 화면 안에서 차례로 할 것
//           { click: "보이는 글자", nth } / { sel: "CSS 선택자", nth } / { js: "실행할 코드" }
//   clip  : 이 선택자의 요소만 잘라 찍음 (없으면 전체 화면)
//   height: 화면 높이 (긴 화면을 한 장에 담을 때)

// 캡처 직전에 화면 글자를 바꾼다 (실명 등을 예시 값으로).
export const MASK = [
  ["김세영", "홍길동"],
  ["김재한", "김철수"],
  ["김태경", "이영희"],
  ["안전 관리워", "안전 관리자"],
  ["honey", "user01"],
];

// 폴링 중에는 추가 창이 열리지 않으므로(경고창), 창을 직접 보이게 해서 찍는다.
const show = (id) => ({ js: `document.getElementById(${JSON.stringify(id)}).hidden = false` });

export const SCREENS = [
  { name: "dashboard", route: "#dashboard" },
  { name: "realtime", route: "#realtime" },
  { name: "realtime-write", route: "#realtime", steps: [{ sel: ".mode-badge.readwrite:not(.nowrite)" }], clip: "#writeModal .modal-card" },
  { name: "devices", route: "#devices", steps: [{ click: "TEMI2KMF" }] },
  { name: "devices-add", route: "#devices", steps: [show("addDeviceModal")], clip: "#addDeviceModal .modal-card" },
  // registers, trends, trends-file, hmi는 1920×1080으로 찍는다(상세 정보가 오른쪽에, 그래프가 넓게): ONLY=registers,trends,trends-file,hmi W=1920 H=1080 SCALE=1 node capture.mjs
  { name: "registers", route: "#registers" },
  { name: "registers-add", route: "#registers", steps: [show("addRegisterModal")], clip: "#addRegisterModal .modal-card" },
  { name: "trends", route: "#trends" },
  { name: "trends-file", route: "#trends", steps: [{ sel: ".tfile-file-item", nth: 1, wait: 3000 }] },
  { name: "hmi", route: "#hmi" },
  { name: "logs", route: "#logs" },
  { name: "users", route: "#users", steps: [{ click: "test3" }] },
  { name: "users-add", route: "#users", steps: [{ click: "사용자 추가" }], clip: "#addUserModal .modal-card" },
  { name: "user-menu", route: "#dashboard", steps: [{ sel: "#userBtn" }] },
  { name: "password-change", route: "#dashboard", steps: [{ sel: "#userBtn" }, { sel: "#changePwBtn" }], clip: "#changePwModal .modal-card" },
  { name: "settings-network", route: "#settings", height: 1500 },
  { name: "settings-network-edit", route: "#settings", steps: [{ click: "주소 설정" }], clip: "#netAddrModal .modal-card" },
  { name: "settings-maintenance", route: "#settings-maintenance", height: 3200 },
  { name: "settings-trend", route: "#settings-trend", height: 1400 },
  { name: "settings-hmi", route: "#settings-hmi" },
  { name: "users-policy", route: "#users", height: 1800, steps: [{ js: "[...document.querySelectorAll(\"h2\")].find(h => h.textContent.includes(\"로그인 보안 설정\")).closest(\"article, section, .panel\").id = \"clipTarget\"" }], clip: "#clipTarget" },
  { name: "set-ports", route: "#settings", height: 1500, clip: "[data-tab=settings] article.panel:nth-of-type(1)" },
  { name: "set-rs485", route: "#settings", height: 1500, steps: [{ js: "[...document.querySelectorAll(\"[data-tab=settings] h2\")].find(h => h.textContent.includes(\"RS485\")).closest(\"article\").id = \"clipTarget\"" }], clip: "#clipTarget" },
  { name: "set-modbus", route: "#settings", height: 1500, steps: [{ js: "[...document.querySelectorAll(\"[data-tab=settings] h2\")].find(h => h.textContent.includes(\"Modbus\")).closest(\"article\").id = \"clipTarget\"" }], clip: "#clipTarget" },
  { name: "mnt-system", route: "#settings-maintenance", height: 3200, clip: "[data-tab=settings-maintenance] .maintenance-system-card" },
  { name: "mnt-backup", route: "#settings-maintenance", height: 3200, clip: "[data-tab=settings-maintenance] .maintenance-param-card:not(#fwCard)" },
  { name: "mnt-firmware", route: "#settings-maintenance", height: 3200, clip: "#fwCard" },
  { name: "mnt-factory", route: "#settings-maintenance", height: 3200, clip: "[data-tab=settings-maintenance] .maintenance-factory-reset-card" },
  { name: "trend-channels", route: "#settings-trend", height: 1600, clip: ".trend-channel-panel" },
  { name: "trend-config", route: "#settings-trend", height: 1600, clip: ".trend-config-panel" },
  { name: "alarm-expanded", route: "#dashboard", steps: [{ click: "펼치기" }] },
  { name: "users-history", route: "#users", height: 1800, steps: [{ js: "[...document.querySelectorAll(\"h2\")].find(h => h.textContent.includes(\"최근 로그인 이력\")).closest(\"article, section, .panel\").id = \"clipTarget\"" }], clip: "#clipTarget" },
  { name: "users-detail", route: "#users", height: 1800, steps: [{ click: "test3" }, { js: "[...document.querySelectorAll(\"h2\")].find(h => h.textContent.includes(\"선택 사용자 정보\")).closest(\"article, section, .panel\").id = \"clipTarget\"" }], clip: "#clipTarget" },
  { name: "factory-reset-confirm", route: "#settings-maintenance", steps: [show("factoryResetModal")], clip: "#factoryResetModal .modal-card" },
  { name: "trend-delete-all", route: "#settings-trend", height: 1600, clip: "[data-tab=settings-trend] .maintenance-factory-reset-card" },
  { name: "hmi-status", route: "#settings-hmi", height: 1400, clip: "[data-tab=settings-hmi] .maintenance-system-card" },
  { name: "hmi-io", route: "#settings-hmi", height: 1400, clip: "[data-tab=settings-hmi] .maintenance-param-card" },
];
