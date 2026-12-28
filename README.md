# SmartRoute (swr)

**임베디드 통신 변환 디바이스**의 백엔드 앱입니다. 현장 장비의 데이터를 Modbus RTU·ASCII·TCP와 PCLink로 읽어 내부 레지스터 테이블에 모으고, 웹 UI(REST API)와 Modbus TCP 서버로 제공합니다.

- 웹 UI는 별도 저장소 `swr_web`에 있습니다.
- **REST API 명세의 정본은 `swr_web/referencs/api-spec.md`이고, 변경 이력은 같은 폴더의 `api-changelog.md`입니다.** 이 README에는 API 목록을 두지 않습니다.
- 장치 이미지(Yocto)는 `meta-swr` 레이어가 만듭니다. 서비스 파일(`swr.service`)도 그쪽에 있습니다.

```
현장 장비 (Modbus RTU/ASCII/TCP, PCLink)
        │  RS-485 / Ethernet
        ▼
  ┌──────────────────┐
  │ swr (Qt6, C++17) │  NXP i.MX6ULL · Linux
  │                  │
  │ PollingManager   │──▶ RegisterTable (실시간 값)
  │ DeviceDatabase   │──▶ SQLite /var/lib/swr/smartroute.db
  │ ApiServer        │──▶ HTTP :8080 (REST API)
  │ ModbusTcpServer  │──▶ Modbus TCP :502 (설정으로 켬)
  │ TrendFileRecorder│──▶ /trend_data/*.tnd
  └──────────────────┘
        │  lighttpd :80 (정적 파일 + /api 프록시)
        ▼
   웹 브라우저 (대시보드 · HMI · 설정 · 유지보수)
```

---

## 하드웨어

| 항목 | 내용 |
|---|---|
| CPU | NXP i.MX6ULL (ARM Cortex-A7) |
| 메모리 | 512 MB DRAM |
| 저장 장치 | eMMC (루트 파티션 하나에 DB·로그·트렌드 파일이 함께 있음) |
| 통신 포트 | RS-485 × 1, Ethernet × 2 |
| IP 주소 | 기본값: 필드 포트(위쪽 RJ45, eth1) `192.168.1.150/24`, 서비스 포트(아래쪽 RJ45, eth0) `192.168.0.150/24`. 관리자가 웹에서 바꿀 수 있고, 바꾸면 재부팅합니다(`docs/spec/spec.md` §15). |

---

## 기능 요약

자세한 동작은 API 명세를 보세요.

- **데이터 수집**
  - RS-485 장비는 `SerialWorker` 스레드 하나가 차례로 폴링합니다(버스 충돌 방지). TCP 장비는 `TcpWorker`가 장비마다 따로 폴링합니다.
  - 같은 종류의 연속된 주소는 한 요청으로 묶어 읽습니다(`docs/architecture/modbus-batch-read.md`).
  - Input Register는 FC04, Discrete Input은 FC02로 읽습니다.
  - 첫 요청에 응답이 없는 장비는 그 주기의 나머지 요청을 보내지 않습니다.
  - 시리얼 포트를 열 수 없으면 5초마다 다시 엽니다.
  - 장비는 최대 `SR_MAX_DEVICES`(10)대, 레지스터는 모든 장비를 합쳐 최대 `SR_MAX_REGISTERS`(500)개까지 등록할 수 있습니다. 장비당 제한은 없습니다.
- **값**
  - 서버는 원본(raw) 워드만 저장하고 내보냅니다. 배율·부호 해석은 웹이 합니다.
  - `byteOrder`는 **워드 순서**만 바꿉니다(워드 안의 바이트는 그대로).
- **쓰기**
  - 큐에 넣고 다음 폴링 주기에 순서대로 보냅니다. 장비의 `retryCount`만큼 재시도합니다.
  - 폴링이 멈춰 있으면 거부합니다.
- **HMI**
  - 태그 종류: 레지스터 태그, 계산 태그(`hmi/HmiExpr`), 설정 태그
  - 화면과 프로젝트 관리, 내보내기·불러오기
- **Modbus TCP 서버**
  - Holding Register 주소 = 레지스터 `unifiedAddress`(0–65534)
  - 레지스터를 바꾸면 재시작 없이 반영됩니다.
  - 여러 워드 레지스터는 첫 워드만 다룹니다.
  - 동시 연결은 최대 `SR_MAX_MODBUS_CLIENTS`(4)개이고, 5번째는 바로 끊습니다. 사라진 마스터는 keepalive로 약 90초 뒤 정리합니다.
- **트렌드 녹화**
  - 최대 16채널, 주기 1·5·10·30·60초, `.tnd` 바이너리 파일(파일당 최대 1GiB, 넘으면 새 파일로 이어 기록)
  - 값이 없으면 구분 값(0xFFFF / 0x8000)을 기록합니다. 여러 워드 레지스터는 첫 워드만 기록합니다.
  - 남은 공간이 10% 미만이면 오래된 파일부터 지웁니다.
  - 재시작하면 녹화를 이어 갑니다.
- **사용자**
  - 역할: admin / manager / user. 권한은 `docs/policy/`를 따릅니다.
  - 동시 로그인 최대 `SR_MAX_WEB_SESSIONS`(4)개, 5번째 로그인이 가장 오래 쉰 세션을 밀어냄
  - 세션 타임아웃은 보안 정책으로 정함(0 = 자동 로그아웃 없음, 기본값)
  - 로그인 실패 잠금
  - 비밀번호는 PBKDF2-SHA256(솔트 포함)으로 저장합니다.
  - 로그인 이력은 최근 5,000건만 보관합니다.
- **유지보수**
  - 백업 ZIP: 설정(트렌드 포함), 장비, 레지스터, 사용자, HMI
  - 복원: 항목을 골라서 하고, 미리 검증합니다.
  - 공장 초기화: DB·설정·트렌드 파일·로그·포트 주소·시간대/NTP를 출고 상태로 되돌린 뒤 재부팅(`docs/spec/spec.md` §14)
  - 펌웨어 업데이트: TM2KMF-STD와 같은 hex(평면 tar + `firmware-rst.sh`) 업로드, 재부팅 중 이미지의 `swr-update.service`가 적용(`maintenance/FirmwareUpdate`, §17)
- **시스템**
  - 시각, NTP, 시간대 설정(작업 스레드에서 실행)
  - 이더넷 포트 주소 설정: systemd-networkd 덮어쓰기 파일에 저장하고 재부팅해 적용(`utils/NetworkSettings`)
  - 리소스·포트 상태
  - 시스템 로그: SQLite, 최근 `SR_MAX_LOG_LINES`건
- **전면 램프·리셋 스위치** (`utils/FrontPanel`, 사양은 `docs/spec/spec.md` §13·§14)
  - NG·OK 램프로 폴링·통신 경보 상태와 상위 Modbus 활동을 보여 줍니다.
  - 리셋 스위치를 5초 누르면 두 포트의 IP 설정을 이미지 기본값으로 되돌리고 재부팅합니다(네트워크 초기화). 공장 초기화는 웹에서만 합니다.
- **생산 검사 모드(TEST MODE)** (`testmode/TestModeServer`, 사양은 `document/SWR100_testmode_spec_v0.1_261223.pdf`). **`SR_TEST_MODE=ON`으로 빌드할 때만 들어갑니다.** 1차 양산 이미지에는 없고, 나중에 펌웨어 업데이트로 추가합니다.
  - 서비스 포트 TCP 5000. 생산 검사 PC가 기존 검교정 프레임(PC-Link SUM, 국번 01)으로 RS-485·필드 포트·램프·MAC·RTC를 검사하고 공장 초기화합니다.
  - `TSTS` 전에는 응답하지 않고, 상태는 메모리에만 둡니다(재시작하면 해제). 다른 동작은 멈추지 않습니다.
- **종료**: SIGTERM을 받으면 트렌드 파일을 닫고, 폴링을 멈추고, 로그를 모두 쓴 뒤 끝납니다.

---

## 빌드

장치용은 wrynose SDK(Qt 6.11)로 크로스 빌드합니다. 앱이 Qt 비공개 API(`QZipWriter`)를 쓰므로, **SDK의 Qt 버전이 장치 이미지와 같아야 합니다.**

```bash
source /opt/imx6ull-core-sdk-wrynose/environment-setup-cortexa7t2hf-neon-poky-linux-gnueabi
cmake -S . -B build/wrynose-Release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/wrynose-Release -j8
```

개발 중 빌드·배포·재시작은 `scripts/redeploy.sh`로 한 번에 할 수 있습니다.

### CMake 옵션 (`-D<KEY>=<VALUE>`)

| 키 | 기본값 | 내용 |
|---|---|---|
| `SR_CONFIG_FILE` | `/etc/swr/config.json` | 설정 파일 |
| `SR_DB_FILE` | `/var/lib/swr/smartroute.db` | 장비·레지스터·사용자·HMI DB |
| `SR_LOG_FILE` | `/var/lib/swr/smartroute_log.db` | 시스템 로그 DB |
| `SR_TFILE_DIR` | `/trend_data` | 트렌드 파일 폴더 |
| `SR_RESTORE_TEMP_DIR` | `/tmp/swr_restore` | 복원 임시 폴더 |
| `SR_API_PORT` | `8080` | REST API 포트 |
| `SR_MAX_DEVICES` | `10` | 등록할 수 있는 최대 장비 수 |
| `SR_MAX_REGISTERS` | `500` | 모든 장비를 합친 최대 레지스터 수 |
| `SR_MAX_MODBUS_CLIENTS` | `4` | Modbus TCP 서버 동시 연결 수 |
| `SR_MAX_WEB_SESSIONS` | `4` | 웹 동시 로그인 수 |
| `SR_MAX_LOG_LINES` | `10000` | 시스템 로그 보관 건수 |
| `SR_LOG_PRINT` | `1` | 로그를 표준 출력(journal)에도 씀 |
| `SR_VERSION` · `SR_REVISION` · `SR_ZCODE` | `1` · `0` · `0` | 제품 버전 정보 |
| `SR_SCHEMA_VERSION` | `1` | 백업 형식 버전(복원 때 같아야 함) |
| `SR_API_LOCAL_ONLY` | `ON` | API를 장치 안(127.0.0.1)에서만 받고 CORS 헤더를 붙이지 않음. 웹 화면은 lighttpd(80)가 `/api`를 넘겨 줍니다. **개발 빌드만 `OFF`**(모든 인터페이스 + CORS, PC에서 8080 직접 호출) |
| `SR_TEST_MODE` | `OFF` | 생산 검사 모드 서버(서비스 포트 TCP 5000)와 램프 시험을 넣음. 1차 양산 이미지는 `OFF` |
| `SR_TREND_DEV_TESTDATA` | `OFF` | **개발 전용.** 트렌드에 실제 값 대신 사인파를 기록 |
| `SR_INIT_DATABASE_SCHEMA` | `OFF` | **개발 전용.** 시작할 때 DB를 지우고 다시 만든 뒤 종료 |

빌드할 때마다 git 커밋을 `build/.../generated/buildinfo.h`에 적습니다(`cmake/buildinfo.cmake`). 커밋하지 않은 변경이 있으면 `<커밋>-dirty.<해시>`가 됩니다. 빌드 시각(UTC, `…Z`)은 이 문자열이 바뀐 빌드의 시각입니다(Yocto가 고정하는 `SOURCE_DATE_EPOCH`는 쓰지 않음). 두 값은 시작 로그와 `GET /api/system/info`(`buildCommit`, `buildTime`)에 나옵니다.

### PC 시험 (HMI 식)

```bash
# PC용 Qt로 빌드합니다. SDK 환경을 source한 셸이면 env -u로 CC·CXX를 뺍니다.
env -u CC -u CXX cmake -S test/hmi_expr -B build/hmi_expr_test -DCMAKE_PREFIX_PATH=~/Qt/6.9.1/gcc_64
env -u CC -u CXX cmake --build build/hmi_expr_test
build/hmi_expr_test/hmi_expr_test ../swr_web/referencs/hmi-testdata-convert.json \
                                  ../swr_web/referencs/hmi-testdata-expr.json
```

---

## 폴더 구조

```
swr/
├── main.cpp                    # 시작·종료 순서, SIGTERM 처리, NTP 설정 반영
├── api/ApiServer.*             # REST API (QHttpServer)
├── config/                     # config.json 읽기·쓰기(원자적 저장)와 값 검사
├── data_collection/
│   ├── comm/                   # 통신 클라이언트 (Modbus RTU/ASCII/TCP, PCLink, PCLink SUM TCP)
│   ├── database/               # SQLite 접근과 마이그레이션 (DeviceDatabase)
│   ├── model/                  # DeviceInfo, RegisterConfig, RegisterState …
│   ├── polling/                # PollingManager, SerialWorker, TcpWorker
│   ├── processor/              # DataCollector (묶음 읽기, 쓰기 큐 처리)
│   └── store/                  # RegisterTable(실시간 값), DeviceList(장비·쓰기 큐)
├── hmi/HmiExpr.*               # HMI 계산 태그 식 해석·계산 (QtCore만 사용)
├── maintenance/                # 백업·복원
├── modbus_server/              # Modbus TCP 서버
├── testmode/                   # 생산 검사 모드 서버 (TCP 5000, SR_TEST_MODE=ON일 때만)
├── TrendHandler/               # .tnd 파일 쓰기·녹화·읽기
├── utils/                      # Logger, SystemMonitor, NetworkPorts, NetworkSettings, PasswordHash, BuildInfo, FrontPanel
├── cmake/buildinfo.cmake       # 빌드 정보 생성
├── scripts/redeploy.sh         # 개발용: 빌드 + 장치 배포 + 재시작
├── test/hmi_expr/              # PC용 HMI 식 시험
└── docs/                       # architecture / policy / spec / archive
```

---

## 장치의 파일

| 경로 | 내용 |
|---|---|
| `/usr/bin/swr` | 앱 (systemd `swr.service`) |
| `/etc/swr/config.json` | 설정. 읽을 수 없으면 `config.json.unreadable`로 옮기고 출고 기본값으로 다시 만듭니다. |
| `/var/lib/swr/smartroute.db` | 장비·레지스터·사용자·로그인 이력·HMI |
| `/var/lib/swr/smartroute_log.db` | 시스템 로그 |
| `/var/lib/swr/trend_recording` | 있으면 재시작 뒤 트렌드 녹화를 이어 갑니다. |
| `/trend_data/*.tnd` | 트렌드 파일 (이름 `yyMMdd_HHmmss.tnd`) |
| `/etc/systemd/network/05-swr-*.network` | 웹에서 바꾼 포트 주소. 없으면 이미지 기본값(`10-`, `20-` 파일)을 씁니다. 공장 초기화 때 지웁니다. |
| `/var/www/html/` | 웹 UI (lighttpd) |
| `/tmp/swr_restore/` | 복원 검증과 적용 사이의 임시 파일 |
| `/etc/firmware/`, `/etc/firmware-rst.flg` | 펌웨어 업데이트 대기 파일과 적용 표시(1 = 다음 부팅에 적용) |
| `/home/root/update/` | 펌웨어 업데이트 결과(`last-result`)와 기록(`update.log`) |

---

## 기본 계정

| 계정 | 비밀번호 | 역할 |
|---|---|---|
| `admin` | `admin` | 관리자 (삭제·비활성화 불가, 로그인 실패로 잠기지 않음, 공장 초기화 때 비밀번호가 이 값으로 돌아감) |

2026-12-01 이전에 설치된 장치는 기본 비밀번호가 `1234`이고, 업데이트해도 바뀌지 않습니다.

---

## 라이선스

Private — All rights reserved.
