# Modbus TCP Server

## 목표

SmartRoute가 수집한 레지스터 데이터를 외부 시스템(HMI, SCADA 등)에 **Modbus TCP 슬레이브**로 노출하는 것이 목표다.

외부 마스터는 SmartRoute에 접속하여:
- 내부 레지스터 테이블의 최신 폴링값을 **읽고**
- 쓰기 가능한 레지스터에 값을 써서 **실제 장비에 전파**할 수 있다.

---

## 전체 구조

```
외부 Modbus TCP 마스터 (HMI / SCADA)
            │
            ▼ TCP 502
    ModbusTcpServer          ← QObject, 외부 인터페이스
            │
            ▼
    ModbusServerImpl         ← QModbusTcpServer 서브클래스 (ModbusTcpServer.cpp 내부)
     ├─ readData() 오버라이드  → RegisterTable 직접 조회 (항상 최신값)
     └─ writeData() 오버라이드 → 쓸 수 있는지 검사 후 쓰기 큐로 전달, 아니면 예외 0x04
            │
            ├── RegisterTable    (폴링 결과 저장소, unifiedAddress 기준 인덱싱)
            └── DeviceList       (RegisterConfig 조회, 쓰기 큐)
```

### 왜 ModbusServerImpl이 필요한가

`QModbusTcpServer`는 자체 내부 레지스터 이미지를 유지하며, 마스터 읽기 요청에 그 이미지로 자동 응답한다.
별도 처리 없이 사용하면 내부 이미지와 `RegisterTable`의 최신 폴링값이 따로 놀게 된다.

Qt는 이 동작을 두 가상 함수로 커스터마이즈할 수 있도록 설계했다:

| 가상 함수 | 기본 동작 | 오버라이드 후 |
|-----------|-----------|---------------|
| `readData()` | 내부 이미지에서 값 반환 | `RegisterTable::state(addr)` 직접 조회 → 항상 최신 폴링값 |
| `writeData()` | 내부 이미지에 값 저장 | 검사 후 `DeviceList::enqueueWrite`. `false`를 돌려주면 Qt가 예외 0x04로 응답 |

`ModbusServerImpl`은 이 두 함수를 오버라이드하기 위한 최소 서브클래스다.
외부에 노출할 필요가 없으므로 헤더 없이 `ModbusTcpServer.cpp` 안에만 정의한다.

---

## 주소 매핑 정책

**`modbusAddress == unifiedAddress`** — 별도 매핑 테이블 없이 직접 대응한다.

`unifiedAddress`는 시스템 전체에서 유일한 레지스터 식별자로:
- **자동 배정**: 1 ~ 4999 (등록 순서대로 DB가 배정)
- **수동 지정**: 5000 ~ 65534 (API에서 사용자가 직접 지정 가능)

서버의 Holding Register 블록은 **0 ~ 65534 전체**다. 요청 때마다 주소로 레지스터를 찾으므로, 레지스터를 추가·변경·삭제해도 서버를 다시 시작할 필요가 없다. 레지스터가 없는 주소는 0을 읽고, 쓰기는 무시한다(정상 응답).

마스터가 Modbus 주소 X를 요청하면 곧바로 `RegisterTable::state(X)`를 조회한다.

---

## 동작 흐름

### 읽기 (FC03 — Holding Register Read)

```
마스터 읽기 요청 (주소 X)
    → Qt가 readData() 호출
    → RegisterTable::state(X) 조회
    → 비트형(Coil/DiscreteInput) : rawCoils[0] → false=0x0000 / true=0x0001
    → 워드형(HoldingRegister 등) : rawRegisters[0] 그대로
    → 마스터에게 값 반환
```

별도 타이머나 주기적 동기화 없이, 마스터가 요청할 때마다 `RegisterTable`에서 직접 꺼내므로 항상 최신 폴링값이 응답된다.

### 쓰기 (FC06 / FC16 — Holding Register Write)

```
마스터 쓰기 요청 (주소 X.., 값 V..)
    → Qt가 writeData() 호출 (dataWritten 시그널은 쓰지 않음: 같은 값이면 Qt가 생략함)
    → forwardWrite(): 주소마다 DeviceList::findByUnifiedAddress
         ├─ 하나라도 쓸 수 없으면 → return false → 예외 0x04, 아무것도 쓰지 않음
         └─ 모두 쓸 수 있으면
                 → DeviceList::enqueueWrite(deviceId, WriteRequest)  (coil이면 coilValues)
                 → 다음 폴링 주기에 DataCollector::flushWrites가 장비로 보냄
```

쓸 수 없는 경우: 읽기 전용, 비활성 장비, input register·discrete input, `length` 2 이상, coil에 0·1이 아닌 값, 폴링이 멈춰 있을 때(쓰기 큐가 닫혀 있음).

---

## 레지스터 타입 변환 정책

내부 통합 레지스터의 모든 타입은 외부에 **Holding Register (FC03) 단일 타입**으로 노출된다.

| 내부 RegisterType | 값 변환 규칙 |
|-------------------|-------------|
| `Coil`, `DiscreteInput` | `rawCoils[0]` → `false=0x0000`, `true=0x0001` |
| `HoldingRegister`, `InputRegister` | `rawRegisters[0]` 그대로 |

여러 워드 레지스터(`length` 2 이상)는 첫 워드만 노출한다. 통신이 끊겨도 마지막 값을 그대로 낸다(Modbus에는 값 품질을 알릴 방법이 없음).

---

## 의존성

| 의존 대상 | 용도 |
|-----------|------|
| `Qt6::SerialBus` | `QModbusTcpServer` 제공 |
| `RegisterTable` | 읽기 요청 시 최신 폴링값 조회 |
| `DeviceList` | 쓰기 요청 시 RegisterConfig 조회 및 WriteRequest 큐잉 |

---

## 주의 사항

- 502는 특권 포트다. swr은 root로 실행되므로 그대로 연다.
- 동시 연결은 `SR_MAX_MODBUS_CLIENTS`(4)개까지다(2026-12-02). `acceptNewConnection()`이 false를 돌려주면 Qt가 소켓을 닫는다. 거부는 WARN 로그로 남기되 1분에 한 번까지만 쓴다(재접속을 반복하는 마스터가 로그를 채우지 않게).
- 받은 소켓에는 TCP keepalive(60초 무통신 뒤 10초 간격 3회)를 켠다. 연결을 닫지 못하고 사라진 마스터가 자리를 계속 차지하지 않고 약 90초 뒤 정리된다.
- 서버 켜기·포트·국번 변경은 설정 저장 뒤 재시작해야 적용된다(`PUT /api/config/modbus-server`).
- `RegisterTable`은 폴링 스레드와 공유되므로 `state()` 같은 뮤텍스 보호 API를 통해서만 접근해야 한다
