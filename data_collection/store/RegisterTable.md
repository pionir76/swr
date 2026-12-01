# RegisterTable 클래스 설명

## 개요

폴링 워커에서 수집한 레지스터/코일 값을 **스레드 안전하게 저장하고 조회**하는 인메모리 저장소입니다.
Modbus RTU/TCP/ASCII, PCLink 등 프로토콜에 무관하게 동일한 저장 구조를 사용합니다.

---

## 내부 저장소 구조

```
m_states: QHash<unifiedAddress, RegisterState>
```

| 저장소 | 역할 |
|--------|------|
| `m_states` | 레지스터 상태: 원시값(rawRegisters/rawCoils), 마지막 갱신 시각, 오류 |

> `unifiedAddress`는 DB INSERT 시 `DeviceDatabase::insertRegister`에서 확정된다. 런타임 ID 발급 로직 없음.
> 원시값(raw)은 별도 테이블 없이 `RegisterState.rawRegisters` / `RegisterState.rawCoils` 에 직접 저장된다.

---

## 핵심 흐름: `updateState`

```
폴링 결과 도착
    │
    ▼
config.unifiedAddress  ← DB에서 로드 시 이미 확정된 값 (< 0이면 즉시 리턴)
    │
    ▼
entry.config = config  ← RegisterConfig 전체 갱신 (초기화 및 폴링 재시작 후 최신화)
    │
    ├─ success == true
    │       ▼
    │   lastUpdated = 현재 시각
    │   rawRegisters / rawCoils 저장 (byteOrder는 수집 단계에서 이미 적용)
    │
    └─ success == false
            ▼
        isValid=false, errorMessage 저장
        lastUpdated/rawRegisters/rawCoils 는 직전 값 유지
        → lastUpdated 미갱신으로 elapsed 축적 → quality가 Normal → Bad로 전이
    │
    ▼
m_states[unifiedId] = entry  (저장 완료)
```

---

## `updateState` 주요 필드 매핑

| `RegisterState` 필드 | 소스 |
|---|---|
| `config` | `RegisterConfig` 파라미터 전체 |
| `config.deviceId` | `RegisterConfig.deviceId` |
| `config.localAddress` | `RegisterConfig.localAddress` (장비 안의 주소) |
| `pollingIntervalMs` | `int pollingIntervalMs` 파라미터 |

---

## `unifiedAddress` — ID 관리

`unifiedAddress`는 DB INSERT 시 `DeviceDatabase::insertRegister`에서 확정됩니다.

### 범위 정책 (`DeviceModels.h`)

| 범위 | 용도 | 상수 |
|---|---|---|
| 1 ~ 4999 | 자동 할당 전용 | `kAutoUnifiedIdMax = 4999` |
| 5000 ~ 65534 | 수동 지정 전용 | `kManualUnifiedIdMin = 5000`, `kManualUnifiedIdMax = 65534` |

- **자동 할당** (`unifiedAddress` 미지정 시): `WHERE unified_register_id < 5000` 범위 내 `MAX + 1` 부여. 범위 소진 시 에러 반환.
- **수동 지정** (`unifiedAddress` 직접 전달 시): `0 ≤ id < 5000` 이면 API에서 400 BadRequest 반환.
- DB에 `UNIQUE INDEX (unified_register_id WHERE >= 0)` 로 중복 방지.

> 이 정책의 목적: 사용자가 수동으로 높은 번지(예: 5555)를 지정해도 자동 할당 번지가 영향받지 않음.

### Modbus Server 주소 표기

`unifiedAddress`가 Modbus PDU 주소로 직접 사용됩니다.

```
전통 5자리 표기 = 40000 + unifiedAddress
예) unifiedAddress=1 → 40001,  unifiedAddress=5000 → 45000
```

`RegisterTable`은 ID를 발급하지 않으며, `config.unifiedAddress` 값을 그대로 사용합니다.

---

## 원시값 원칙

서버는 배율(`scale`)·부호(`isSigned`)·범위(`minValue`/`maxValue`)를 계산하지 않습니다. API는 `rawWords`(상위 워드 먼저)와 레지스터 설정을 내려 주고, 물리값 계산과 범위 초과 표시는 프론트가 합니다(2026-11-20, 실시간 원본값 전환 3단계).

---

## 스레드 안전성

모든 public 메서드에서 `QMutexLocker locker(&m_mutex)` 로 진입 즉시 락을 잡습니다.
`m_mutex`가 `mutable`로 선언되어 있어 `const` 조회 메서드도 락을 사용할 수 있습니다.

---

## Modbus Server 연동

`RegisterTable`은 외부 Modbus 마스터에게 데이터를 제공하는 **단일 소스**입니다.

### 노출 정책

| 항목 | 정책 |
|---|---|
| 레지스터 타입 | 원본 타입과 상관없이 **Holding Register 영역 하나**로 노출 (FC03 읽기, FC06·FC16 쓰기) |
| 주소 | `unifiedAddress` == Modbus 주소. 주소표는 0–65534 전체이고, 레지스터가 없는 주소는 0을 읽음 |
| 비트형 | `rawCoils[0]` → `0x0000` / `0x0001` |
| 여러 워드 레지스터 | 첫 워드만 노출. 쓰기는 거부 |
| 쓰기 거부 (예외 0x04) | 읽기 전용, 비활성 장비, input register·discrete input, `length` 2 이상, coil에 0·1 아닌 값, 폴링 정지 중. FC16은 하나라도 걸리면 전체 거부 |

### 데이터 흐름

```
[외부 Modbus 마스터]
    │ FC03 읽기 / FC06·FC16 쓰기
    ▼
ModbusTcpServer (QModbusTcpServer의 readData/writeData 재정의)
    ├─ 읽기: 주소 → RegisterTable::state(주소) → 첫 워드
    └─ 쓰기: 주소 → DeviceList::findByUnifiedAddress → DeviceList::enqueueWrite
             → 다음 폴링 주기에 DataCollector::flushWrites가 장비로 보냄
```

요청마다 주소를 찾아보므로 레지스터를 추가·변경·삭제해도 서버를 다시 시작할 필요가 없습니다.

---

## 요약

> **"폴링 원시값을 받아서 → unifiedAddress를 키로 스레드 안전하게 보관하는 인메모리 상태 테이블. 웹 API, HMI, 트렌드, Modbus 서버가 모두 여기서 읽음"**
