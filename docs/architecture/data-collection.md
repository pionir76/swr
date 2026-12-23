# SmartRoute 데이터 수집 엔진 아키텍처

## 목표

- SQLite DB에서 대상 장비 목록, 연결 방법, 읽어올 레지스터 항목 정보를 직접 조회한다.
- Modbus RTU/TCP/ASCII, PCLink, PCLinkSum 통신을 추상화하여 대상 장비 설정에 따라 통신을 시작하고, 폴링 방식으로 데이터를 읽어온다.
- 수집된 데이터를 내부 레지스터 테이블에 전달하여 실시간 상태를 유지한다.
- 웹 UI에서 발생하는 API 요청을 QHttpServer로 수신하여 SQLite DB를 조회/갱신한 뒤 JSON으로 응답한다.

## 폴더 구조

```
swr/
  main.cpp
  CMakeLists.txt
  config/                         ← 앱 설정 로더
    AppConfig.h
    AppConfig.cpp
    SystemConfig.h
    SystemConfig.cpp
  utils/                          ← 공통 유틸리티
    Logger.h
    Logger.cpp
    SystemMonitor.h
    SystemMonitor.cpp
    NetworkPorts.h                ← 필드·서비스 포트 상태 (읽기 전용)
    NetworkPorts.cpp
  api/                            ← 앱 인터페이스 계층 (Web UI ↔ Qt App)
    ApiServer.h
    ApiServer.cpp
  data_collection/                ← 데이터 수집 엔진 (장비 → 내부 저장소)
    database/
      DeviceDatabase.h
      DeviceDatabase.cpp
    model/
      DeviceModels.h              (DeviceInfo, DeviceConnection, RegisterConfig, RegisterState, PollingConfig, UserInfo, WriteRequest)
      UnifiedRegister.h
    comm/
      IDeviceClient.h             ← 공통 통신 인터페이스 (프로토콜 추상화)
      DeviceClientFactory.h
      DeviceClientFactory.cpp
      SerialBus.h                 ← RS485 단일 버스 공유 추상화
      SerialBus.cpp
      RegisterExecutor.h
      RegisterExecutor.cpp
      modbus/
        ModbusRTUClient.h
        ModbusRTUClient.cpp
        ModbusTCPClient.h
        ModbusTCPClient.cpp
        ModbusASCIIClient.h
        ModbusASCIIClient.cpp
      pclink/
        PcLinkFrame.h             ← Samwontech PC-Link 프레임 (RSD/WSD, SUM 선택) — RS-485·TCP 공용
        PcLinkFrame.cpp
        PcLinkClient.h            ← Samwontech PC-Link / PC-Link SUM over RS485
        PcLinkClient.cpp
        PcLinkSumTCPClient.h      ← Samwontech PCLink+SUM over TCP
        PcLinkSumTCPClient.cpp
    polling/
      PollingManager.h
      PollingManager.cpp
      SerialWorker.h
      SerialWorker.cpp
      TcpWorker.h
      TcpWorker.cpp
    processor/
      DataCollector.h
      DataCollector.cpp
    store/
      RegisterTable.h
      RegisterTable.cpp
      DeviceList.h
      DeviceList.cpp
```

## 구성 요소별 역할

### 0) `config/`  _(앱 설정 계층)_

- `config.json` 파일(경로: `SR_CONFIG_FILE`)을 파싱하여 `AppConfig` 구조체를 반환한다.
- RS485 설정, 시스템 설정(hostname, NTP) 등을 담는다. 이더넷 포트 주소는 OS 이미지가 고정하므로 담지 않는다(필드 포트 192.168.1.150, 서비스 포트 192.168.0.150).
- `SystemConfig` 싱글턴을 통해 앱 전역에서 설정값을 조회한다.
- `factoryReset()` 으로 config 파일이 없을 때 기본값 파일을 생성한다.

### 1) `api/`  _(앱 인터페이스 계층 — `data_collection/` 외부)_

- QHttpServer 기반 REST API 서버
- lighttpd가 전달하는 Web UI의 API 요청을 수신하여 처리
- `data_collection/` 내부 모듈(`DeviceDatabase`, `RegisterTable`, `DeviceList`, `PollingManager`)을 조합하여 JSON 응답 반환
- 네임스페이스: `Api`

주요 파일

- `ApiServer` : QHttpServer 라우팅 및 핸들러 등록

**구현된 엔드포인트**

| 그룹 | 메서드 | 경로 |
|---|---|---|
| 인증 | POST | `/api/login` |
| 인증 | POST | `/api/logout` |
| 인증 | GET | `/api/session` |
| 대시보드 | GET | `/api/dashboard` |
| 폴링 제어 | GET | `/api/polling/status` |
| 폴링 제어 | POST | `/api/polling/start` |
| 폴링 제어 | POST | `/api/polling/stop` |
| 장비 | GET | `/api/devices` |
| 장비 | GET | `/api/devices/status` |
| 장비 | POST | `/api/devices` |
| 장비 | PUT | `/api/devices/:id` |
| 장비 | DELETE | `/api/devices/:id` |
| 레지스터 | GET | `/api/devices/:id/registers` |
| 레지스터 | POST | `/api/devices/:id/registers` |
| 레지스터 | PUT | `/api/registers/:id` |
| 레지스터 | DELETE | `/api/registers/:id` |
| 레지스터 | POST | `/api/registers/:id/write` |
| 실시간 값 | GET | `/api/registers/realtime` |
| 로그 | GET | `/api/logs` |
| 사용자 | GET | `/api/users` |
| 사용자 | POST | `/api/users` |
| 사용자 | PUT | `/api/users/:username` |
| 사용자 | DELETE | `/api/users/:username` |
| 사용자 | PUT | `/api/users/:username/password` |
| 사용자 | PUT | `/api/users/:username/status` |
| 사용자 | GET | `/api/users/login-history` |
| 사용자 | DELETE | `/api/users/login-history` |
| 사용자 | GET | `/api/users/security-policy` |
| 사용자 | PUT | `/api/users/security-policy` |
| 시스템 설정 | GET | `/api/config` |
| 시스템 설정 | POST | `/api/config/reset` |
| 시스템 설정 | PUT | `/api/config/serial` |
| 시스템 설정 | PUT | `/api/config/system` |
| 시스템 설정 | PUT | `/api/config/modbus-server` |
| 시스템 | POST | `/api/system/restart` |
| 시스템 | GET | `/api/system/info` |
| 시스템 | GET | `/api/system/resources` |
| 시스템 | GET | `/api/system/network` |
| 유지보수 | GET | `/api/maintenance/backup` |
| 유지보수 | POST | `/api/maintenance/restore/validate` |
| 유지보수 | POST | `/api/maintenance/restore/apply` |
| 유지보수 | POST | `/api/maintenance/factory-reset` |

### 2) `database/`

- SQLite DB에 직접 접근하여 장비 정보와 레지스터 항목을 조회하는 모듈
- Qt의 `QSqlDatabase` / `QSqlQuery`를 사용하여 구현
- 웹 API를 통한 장비 등록/수정/삭제 요청 시 DB 갱신도 담당
- 사용자 인증(`validateUser`) 및 사용자 CRUD 담당

주요 파일

- `DeviceDatabase` : 장비 목록, 레지스터 테이블, 사용자 정보, 폴링 설정을 조회/갱신하는 단일 DB 접근 클래스

### 3) `model/`

- DB에서 읽어온 장비 정보를 담는 도메인 모델
- 장비 연결 정보, 레지스터 정의, 폴링 주기/타임아웃 정보 등을 포함

주요 모델

- `DeviceInfo` : 장비 식별 정보, 장비명, 연결 정보, 레지스터 목록, 폴링 설정, 런타임 상태
- `DeviceConnection` : Serial / TCP 연결 방식, 프로토콜(ModbusRtu/ModbusTcp/ModbusAscii/PcLink/PcLinkSum), IP, 슬레이브 ID, 바이트 오더, 타임아웃
- `RegisterConfig` : DB PK(`id`), 레지스터 주소, 타입(Coil/DiscreteInput/HoldingRegister/InputRegister/WordRegister/BitRegister), 스케일, 단위, 바이트 오더, 비트 레이블, unifiedRegisterId
- `PollingConfig` : 폴링 주기(ms), 재시도 횟수
- `RegisterState` : `RegisterConfig` + 수집된 실시간 값, 스케일 적용 결과, 유효성 상태, 마지막 갱신 시각
- `UserInfo` : 사용자 ID/명/비밀번호 해시·솔트/권한(User/Manager/Admin)
- `WriteRequest` : 레지스터 쓰기 요청 정보 (RegisterConfig + rawValues/coilValues)

### 4) `comm/`

- Modbus RTU/TCP/ASCII, PCLink, PCLinkSum 통신을 추상화하여 공통 인터페이스를 제공
- 연결 설정에 따라 적절한 클라이언트를 생성

주요 파일

- `IDeviceClient` : 공통 인터페이스 (`connect()`, `disconnect()`, `readWords()`, `readBits()`, `writeWords()`, `writeBits()`)
- `SerialBus` : RS485 단일 물리 포트(`QSerialPort`)를 감싸는 래퍼. `SerialWorker`가 소유하며, 동일 버스를 공유하는 모든 시리얼 클라이언트에 `SerialBus&` 참조로 전달됨
- `modbus/ModbusRTUClient` : RS485 기반 Modbus RTU 구현 (CRC16), `SerialBus&` 사용
- `modbus/ModbusTCPClient` : Ethernet 기반 Modbus TCP 구현 (MBAP Header, QTcpSocket)
- `modbus/ModbusASCIIClient` : RS485 기반 Modbus ASCII 구현 (LRC), `SerialBus&` 사용
- `pclink/PcLinkFrame` : 삼원테크 PC-Link 프레임 만들기·해석(`STX 국번 RSD,개수,주소 [SUM] CR LF`), RS-485와 TCP가 같이 씀
- `pclink/PcLinkClient` : Samwontech PC-Link·PC-Link SUM over RS485, `SerialBus&` 사용 (생성자의 withSum으로 구분)
- `pclink/PcLinkSumTCPClient` : Samwontech PCLink+SUM over TCP (QTcpSocket, RSD/WSD 연속 읽기/쓰기)
- `DeviceClientFactory` : `DeviceConnection` 설정을 바탕으로 적합한 `IDeviceClient` 생성. 시리얼 프로토콜은 `SerialBus*`를 추가 인자로 받음
- `RegisterExecutor` : `RegisterConfig` 기반 읽기/쓰기 실행, 바이트 오더 처리, 최대 읽기 수량 제한(64 words/coils), 배치 읽기(`readBatch`) 지원

### 5) `polling/`

- 폴링 스케줄링 엔진
- 연결 타입(Serial/TCP)별로 별도 워커 스레드를 분리하여 병렬 폴링

주요 파일

- `PollingManager` : 장비 목록에서 Serial/TCP를 분리, `SerialWorker`와 `TcpWorker`를 생성·관리
- `SerialWorker` : QThread 기반. 스레드 시작 시 `SerialBus`를 생성하고 포트를 오픈한 뒤, `DeviceClientFactory`로 각 장비의 클라이언트를 생성하여 `DataCollector`에 전달. 모든 Serial 장비를 순차 폴링 (RS485 단일 버스 특성상 순차 처리). 포트를 열 수 없거나 쓰다가 고장 나면(`SerialBus::hasFatalError`) 닫고 5초마다 다시 열며, 그동안 장비는 `serial bus not open` 오류로 보고
- `TcpWorker` : QThread 기반, 장비 1개당 독립 스레드로 TCP 폴링. `DeviceClientFactory`로 클라이언트를 생성하여 `DataCollector`에 전달

### 6) `processor/`

- 실제 통신 수행과 결과 처리 흐름
- `SerialWorker`/`TcpWorker`가 `DataCollector`를 생성하여 사용

주요 파일

- `DataCollector` : 생성자에서 `unique_ptr<IDeviceClient>`를 받아 즉시 `RegisterExecutor`를 구성함. `initialize()` 없음.
  - `collectAllFields()`: 연속 주소 필드를 배치로 묶어 단일 요청 처리. 타입별 함수 코드(coil FC01, discrete input FC02, holding FC03, input FC04). 한 배치가 **응답 없음**(타임아웃·연결 실패·포트 닫힘, `IDeviceClient::lastFailureWasSilence`)으로 실패하면 그 장비의 나머지 배치는 보내지 않고 같은 오류로 채움. 장비가 예외로 응답한 경우는 계속 진행
  - `flushWrites()`: WriteRequest 큐를 순서대로 처리. 실패하면 같은 레지스터에 더 나중 값이 있을 때는 버리고, 없으면 `retryCount`만큼 남은 요청과 함께 큐 앞에 되돌려 다음 주기에 다시 보냄. 끝내 실패하면 시스템 로그 WARN
  - 워커의 실행 플래그(`setRunFlag`)가 꺼지면 다음 요청 전에 멈추므로, 폴링 정지는 요청 하나 길이 안에 끝남

### 7) `store/`

- 수집된 데이터를 메모리에 보관하고 실시간 레지스터 테이블을 관리
- QMutex로 스레드 안전 보장
- 웹 API, Modbus TCP 서버 등 다른 모듈과 데이터 공유

주요 파일

- `RegisterTable` : 실시간 레지스터/코일 상태 저장소(unifiedAddress 키). 원본 값만 보관하고 스케일·범위는 계산하지 않음
- `DeviceList` : 메모리 내 장비 목록 캐시, 런타임 상태 갱신, WriteRequest 큐 관리. 폴링이 멈춰 있으면 쓰기를 받지 않음(`setAcceptingWrites`)

### 8) `utils/`

- 공통 유틸리티
- `Logger`(SQLite 비동기 로거, `logging.md`), `SystemMonitor`(리소스), `NetworkPorts`(포트 상태 읽기), `PasswordHash`, `BuildInfo`

## 프로그램 시작 순서 (Startup Flow)

```
[1] main.cpp
    SIGTERM·SIGINT 처리기 설치 (받으면 이벤트 루프를 끝내고 정리 순서로 진행)
    config.json 로드 → AppConfig 파싱 (없으면 기본값 생성, 읽을 수 없으면 .unreadable로 옮기고 기본값 생성)
    SystemConfig::init(config) — 전역 설정 등록
    → Logger 초기화 (SR_LOG_FILE, 최대 SR_MAX_LOG_LINES 줄)
    → NTP 서버 설정을 /etc/ntp.conf에 반영 (이더넷 주소는 OS 이미지가 고정)

[2] DeviceDatabase
    SQLite DB 오픈 (SR_DB_FILE)
    장비 목록 (DeviceInfo + DeviceConnection + RegisterConfig + PollingConfig) 조회

[3] DeviceList
    DeviceDatabase에서 읽어온 DeviceInfo 목록으로 메모리 캐시 초기화

[4] PollingManager
    DeviceList에서 Serial / TCP 장비 분리
    Serial 장비 → SerialWorker 1개 스레드 (순차 폴링)
    TCP 장비 → TcpWorker N개 스레드 (장비별 독립 폴링)

[5] ApiServer (QHttpServer)
    지정 포트(SR_API_PORT, 기본 8080)에서 HTTP 수신 대기
    제품 빌드는 127.0.0.1에서만 받는다(SR_API_LOCAL_ONLY=ON). 브라우저 요청은 lighttpd(80)를 거쳐 오므로
    로그인 이력·로그의 PC 주소는 lighttpd가 붙인 X-Forwarded-For의 마지막 값을 쓴다(루프백 요청일 때만).
    Web UI에서 장비 조회/등록/수정/삭제 요청 → DeviceDatabase 조회/갱신 + DeviceList 동기화 → JSON 응답
    Web UI에서 실시간 레지스터 값 요청 → RegisterTable 조회 → JSON 응답
    폴링 제어 요청 → PollingManager.start() / stop()
    레지스터 쓰기 요청 → DeviceList.enqueueWrite() → Worker 다음 사이클에서 flushWrites() 처리

[6] 폴링 루프 (Worker Thread 반복)
    SerialWorker (스레드 시작 시 1회):
      SerialBus 생성 → 포트 오픈 (SystemConfig::rs485())
      각 장비별: DeviceClientFactory → IDeviceClient 생성(SerialBus& 전달) → DataCollector 생성
    TcpWorker (스레드 시작 시 1회):
      DeviceClientFactory → IDeviceClient 생성 → DataCollector 생성

    폴링 사이클 반복:
      DataCollector.collectAllFields() → buildBatches() → RegisterExecutor.readBatch()
        → IDeviceClient.readWords() / readBits()
      RegisterTable.updateState() 갱신
      DataCollector.flushWrites() → WriteRequest 큐 처리
      DeviceList.updateStatus() (폴링 성공/실패 상태 갱신)

[7] 이어서 ModbusTcpServer(설정으로 켠 경우), SystemMonitor, TrendFileRecorder(녹화 중에 꺼졌으면 새 파일로 재개), ApiServer 순으로 시작

[종료] app.exec() 반환 뒤: 트렌드 파일 닫기 → Modbus 서버 정지 → 폴링 정지 → Logger::shutdown() (남은 로그 기록)
```

## 데이터 흐름

1. 시작 시 `DeviceDatabase`가 SQLite DB를 직접 조회하여 `DeviceInfo`(연결 정보 + 레지스터 목록 + 폴링 설정)를 반환한다.
2. `DeviceList`가 목록을 메모리에 캐시하고, `PollingManager`가 Serial/TCP 분류 후 Worker 스레드를 시작한다.
3. `SerialWorker`는 스레드 시작 시 `SerialBus`를 생성하고 포트를 오픈한 뒤, 장비별 클라이언트를 생성하여 `DataCollector`에 전달한다. 이후 모든 `DataCollector`가 동일한 `SerialBus`를 공유하므로 RS485 포트 충돌이 없다.
4. 각 Worker는 폴링 주기마다 `DataCollector.collectAllFields()`를 호출한다. 내부에서 연속 주소 필드를 배치로 묶어 `RegisterExecutor.readBatch()` → `IDeviceClient`로 최소 횟수의 통신을 수행한다.
5. 읽어온 원본 데이터는 `RegisterTable.updateState()`로 전달되어 실시간 상태가 갱신된다(스케일·범위는 웹이 계산).
6. 웹 UI에서 API 요청이 오면 `ApiServer`(QHttpServer)가 수신하여 `DeviceDatabase` 또는 `RegisterTable`을 조회하고 JSON으로 응답한다.
7. 장비 등록/수정/삭제 시 `DeviceDatabase`와 `DeviceList` 양쪽을 동기화(`syncAddDevice` 등)한다.
8. 레지스터 PUT/DELETE는 DB의 `id` 컬럼을 식별자로 사용한다 (address+type 조합 불가).

## 지원 프로토콜

| 프로토콜 | 연결 방식 | 구현 상태 |
|---|---|---|
| Modbus RTU | RS485 (Serial) | 완료 |
| Modbus ASCII | RS485 (Serial) | 완료 |
| Modbus TCP | Ethernet (TCP) | 완료 |
| PCLink | RS485 (Serial) | 완료 (2026-12-04 삼원테크 형식으로 다시 작성) |
| PCLink+SUM | RS485 (Serial) | 완료 (2026-12-04) |
| PCLink+SUM TCP | Ethernet (TCP) | 완료 |
