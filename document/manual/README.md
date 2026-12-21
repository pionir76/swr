# SWR100 사용 설명서 작업 안내

매뉴얼을 장별로 나눠 쓰기 위한 안내입니다. 새 세션은 이 파일부터 읽습니다.

## 1. 폴더

| 경로 | 내용 | 누가 고치나 |
|---|---|---|
| `00-outline.md` | 목차와 절 번호 (기준) | 목차를 바꿀 때만 |
| `00-facts.md` | 사양 수치, 화면 항목 이름 (단일 출처) | 사실이 바뀌거나 새로 확인했을 때 |
| `src/NN-이름.md` | 장별 본문 | **그 장을 맡은 세션만** |
| `src/meta.json` | 표지, 버전, 개정 이력 | 최종 빌드 때 |
| `assets/style.css` | 디자인 | 공용. 장 세션은 고치지 않음 |
| `assets/screens/` | 화면 캡처(`.jpg` 전체 화면, `.png` 잘라 찍은 창)와 화면 글자(`.txt`) | 캡처 스크립트 |
| `tools/build.mjs` | 빌드 | 공용. 장 세션은 고치지 않음 |
| `tools/capture.mjs`, `screens.mjs` | 화면 캡처 | 공용 |
| `out/chapters/` | 장별 검토용 PDF | 빌드 결과 |
| `out/SWR100_manual.pdf` | 전체 PDF (최종 승인 때 빌드) | 빌드 결과 |

## 2. 진행 상태

| 파일 | 장 | 상태 |
|---|---|---|
| `00-front.md` | 안전 주의 사항, 읽는 법 | 초안 |
| `01-intro.md` ~ `07-registers.md` | 1~7장 | 초안 (시안 검토 중) |
| `08-realtime.md` ~ `16-troubleshooting.md` | 8~16장 | 초안 |
| `90-appendix.md` | 부록 A~F | 초안 |

## 3. 장 세션이 할 일

1. 이 파일, `00-facts.md`, `00-outline.md`의 해당 장, 본보기 `src/06-devices.md`를 읽습니다.
2. 필요한 화면의 글자는 `assets/screens/<이름>.txt`로 확인합니다. **이미지는 꼭 필요할 때만 엽니다**(토큰이 많이 듭니다).
3. `src/NN-이름.md`를 씁니다. 절 번호와 제목은 `00-outline.md`를 따릅니다.
4. `cd tools && node build.mjs NN`으로 빌드합니다. `out/chapters/NN-이름.pdf`가 나옵니다. 경고(`! 그림 없음`)가 없는지 확인합니다.
5. 끝나면 이 파일 2절의 상태를 고치고, 사용자에게 확인이 필요한 내용을 알립니다.

하지 않는 일:
- 다른 장의 파일, `style.css`, `build.mjs`를 고치지 않습니다. 필요하면 사용자에게 요청 사항으로 알립니다.
- 화면 캡처를 직접 돌리지 않습니다(동시에 두 개를 돌릴 수 없고, 장치의 동시 로그인은 4개까지입니다). 없는 화면은 사용자에게 알립니다.
- `docs/`, `document/*.html` 원문은 `00-facts.md`에 없는 내용을 확인할 때만 읽습니다. 새로 확인한 사실은 `00-facts.md`에 보탭니다.
- 확인하지 못한 내용을 사실처럼 쓰지 않습니다. `> **자료 필요**` 상자로 남깁니다.

## 4. 글쓰기 규칙

- **독자**: 제품을 설치하고 운영하는 사람(설비 담당자). 개발 용어(API, DB, 스레드, 함수 이름)를 쓰지 않습니다.
- **문체**: 설명은 "~합니다", 지시는 "~하십시오" 또는 순서 목록의 "~합니다". 한 문장에 한 가지만.
- **장의 틀**: 첫 줄에 이 장에서 하는 일과 필요한 등급 → 화면 보기 → 하는 방법(순서 목록) → 항목 표 → "알아 둘 점".
- **용어** (왼쪽으로 통일)

| 쓰는 말 | 쓰지 않는 말 |
|---|---|
| 장비 | 디바이스, 기기 (SWR100 자신은 "제품") |
| 레지스터 | 태그(HMI 태그와 레지스터의 태그명은 예외), 포인트 |
| 폴링 | 스캔, 수집 주기 |
| 통합 주소 | unified address, 내부 주소 |
| 필드 포트 / 서비스 포트 | eth1 / eth0, LAN1 / LAN2 |
| 상위 시스템 | 마스터, 클라이언트 (Modbus 용어가 필요할 때는 "Modbus TCP 마스터") |
| 관리자 / 매니저 / 일반사용자 | admin / manager / user |
| 통신 경보 | 통신 알람 |
| 출고 기본값 | 디폴트, 공장값 |
| 화면의 이름은 화면에 나온 그대로 | (예: "시스템 유지보수", "Slave ID", "바이트 오더") |

- **표기**
  - 버튼: `**[저장]**`. 뒤에 조사가 오면 한 칸 띄웁니다: `**[저장]** 을 누릅니다`.
  - 메뉴 경로: `**시스템 설정 > 네트워크**`
  - 입력값, 주소, 파일 이름: `` `192.168.0.150` ``
  - 다른 곳 참조: "(8.1절)", "6장", "부록 D". 링크는 걸지 않습니다.
  - 수치는 `00-facts.md`의 값을 씁니다. 범위는 "100~60,000ms"처럼 물결표.
- **순서 목록**(`1.`)은 사용자가 차례로 하는 일에만 씁니다. 번호가 동그라미로 나옵니다.
- **강조 상자**: 인용문 첫 줄에 종류를 굵게 씁니다. 종류는 `참고`, `알아 두기`, `주의`, `경고`, `자료 필요` 다섯 가지입니다.

```markdown
> **주의**
> 장비를 삭제하면 그 장비의 레지스터도 함께 지워집니다.
```

  - `경고`: 사람이 다치거나 설비가 움직일 수 있는 것 / `주의`: 데이터가 지워지거나 통신이 끊기는 것 / `참고`: 도움말
  - `자료 필요`: 받아야 할 자료의 자리 표시. 최종본에서 없앱니다.
- **그림**: 문단 하나에 그림 하나. 캡션은 대괄호 안, 크기는 따옴표 안에 씁니다. 번호("그림 6-1")는 빌드가 붙입니다.

```markdown
![장비 관리 화면](screens/devices.jpg)
![신규 장비 등록 창](screens/devices-add.png "w60")
```

  - 전체 화면(`.jpg`)은 크기를 쓰지 않습니다. 잘라 찍은 창(`.png`)은 `w40`~`w70`으로 줄입니다. 세로로 긴 그림은 `h150`(높이 150mm 제한)을 함께 씁니다: `"w50 h150"`.
  - 한 장에 전체 화면은 1~2장이면 충분합니다. 같은 화면을 두 번 넣지 않습니다.
- **표**: 항목 설명은 표로 씁니다. 첫 칸이 항목 이름입니다. 셀 안의 줄바꿈은 `<br>`.

## 5. 쓸 수 있는 화면

| 장 | 파일 (`assets/screens/`) |
|---|---|
| 8 | `realtime.jpg`, `realtime-write.png`, `alarm-expanded.jpg` |
| 9 | `trends.jpg`, `trends-file.jpg`, `trend-channels.png`, `trend-config.png`, `trend-delete-all.png` |
| 10 | `hmi.jpg`, `hmi-status.png`, `hmi-io.png` |
| 11 | `set-modbus.png` |
| 12 | `users.jpg`, `users-add.png`, `users-detail.png`, `users-policy.png`, `users-history.png`, `user-menu.jpg`, `password-change.png` |
| 13 | `logs.jpg`, `alarm-expanded.jpg` |
| 14 | `set-ports.png`, `settings-network-edit.png`, `set-rs485.png`, `mnt-system.png` |
| 15 | `mnt-backup.png`, `mnt-firmware.png`, `mnt-factory.png`, `factory-reset-confirm.png` |
| 1~7 (사용 중) | `login.jpg`, `dashboard.jpg`, `devices.jpg`, `devices-add.png`, `registers.jpg`, `registers-add.png` |

- 창 크기는 1366 × 900입니다. 다시 찍기: `cd tools && node capture.mjs` (전체) 또는 `ONLY=devices node capture.mjs`.
- 화면의 실명은 `screens.mjs`의 `MASK`가 예시 이름으로 바꿔 찍습니다.
- 복원 검증 창, 펌웨어 파일을 올린 뒤의 목록처럼 파일을 올려야 나오는 화면은 아직 없습니다.

## 6. 빌드

```bash
cd document/manual/tools
npm install            # 처음 한 번 (marked, pagedjs)
node build.mjs 08      # 한 장만 → out/chapters/08-realtime.pdf
node build.mjs         # 전체 → out/SWR100_manual.pdf (표지, 목차, 연속 쪽 번호)
node build.mjs 08 --shots 1,2   # 검토용 쪽 이미지 → out/preview/p001.png
```

- Node 22 이상과 Chrome(또는 Edge)이 필요합니다. 쪽 나눔과 목차 쪽 번호는 paged.js가 처리합니다.
- 최종 승인 때는 장별 PDF를 이어 붙이지 않고 `node build.mjs`로 전체를 한 번에 만듭니다.

## 7. 새 세션 시작 문구

아래를 새 세션에 붙여 넣고 장 번호만 바꿉니다.

```text
SWR100 사용 설명서의 8장(실시간 모니터링)과 9장(트렌드 기록)을 써 줘.
먼저 document/manual/README.md를 읽고 거기 적힌 순서와 규칙을 따라.
다 쓰면 장별로 빌드해서 PDF를 만들고, 내가 확인해야 할 내용을 알려 줘.
```
