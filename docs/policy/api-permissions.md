# API 권한 정책

권한은 `docs/policy/user-management.md`(사용자 관리 정책)를 따른다. 2026-12-01 정책 문서 기준으로 맞췄다.

- **USER:** 조회만 한다(대시보드, 실시간, 레지스터 값, 트렌드, 로그, HMI 화면).
- **MANAGER:** 장비·레지스터·폴링·HMI·트렌드 녹화를 관리하고 장비에 값을 쓴다.
- **ADMIN:** 사용자 계정, 로그인 보안 정책, 시스템 설정(NTP·시간·시간대·이더넷 포트 주소·Modbus 서버·설정 초기화), 재시작, 백업·복원, 공장 초기화, 펌웨어 업데이트, 로그인 이력(감사 기록)을 맡는다.

## 권한 체계

`requireAuth(request, RequiredRole)` 한 곳에서 인증·인가를 처리한다.

| RequiredRole | 대상 | 실패 응답 |
|---|---|---|
| `Any` (기본값) | 로그인한 모든 사용자 | 401 Unauthorized |
| `ManagerOrAbove` | Manager 또는 Admin | 403 Forbidden |
| `AdminOnly` | Admin 전용 | 403 Forbidden |

**처리 순서:**
1. Authorization 헤더 없음 → 401
2. 세션에 토큰 없음(미로그인·만료) → 401
3. `Any` → 통과
4. DB 사용자 조회 실패 → 401
5. 권한 부족 → 403
6. 통과

---

## 특이 사항

- **`handleLogout`**: `requireAuth` 없음 — 만료 토큰으로도 로그아웃 가능해야 하므로 의도적
- **`handleGetSystemLanguage`**: 인증 없음 — 로그인 화면이 언어를 먼저 읽는다
- **`handleGetUsers`**: `Any`로 진입하지만 Admin이 아니면 **자기 계정 한 건만** 돌려준다. 웹 화면이 이 목록에서 자기 역할을 찾는다(`GET /api/session`의 `role`로도 알 수 있다)
- **`handlePutUserPassword`**: `Any`로 진입 후 내부에서 isSelf/isAdmin 분기
  - 본인 → `currentPassword` 검증 필요
  - Admin → `currentPassword` 없이 변경 가능
  - 타인(Manager 포함) → 403 Forbidden
- **Default Admin(id=0)**: `handlePutUser`, `handleDeleteUser`, `handlePutUserStatus` 에서 id==0 이면 수정·삭제·상태변경 모두 차단 (403)

---

## 엔드포인트별 권한

코드(`ApiServer::setupRoutes`와 각 핸들러의 `requireAuth`)와 같아야 한다.

### RequiredRole::Any — 로그인한 모든 사용자

| 메서드 | 경로 | 핸들러 |
|---|---|---|
| GET | `/api/session` | `handleSession` |
| GET | `/api/dashboard` | `handleGetDashboard` |
| GET | `/api/polling/status` | `handleGetPollingStatus` |
| GET | `/api/devices` | `handleGetDevices` |
| GET | `/api/devices/status` | `handleGetDeviceStatus` |
| GET | `/api/devices/:arg/registers` | `handleGetRegisters` |
| GET | `/api/registers/unified-id/check` | `handleCheckUnifiedId` |
| GET | `/api/registers/realtime` | `handleGetRealtime` |
| GET | `/api/logs` | `handleGetLogs` |
| GET | `/api/users` | `handleGetUsers` |
| PUT | `/api/users/:arg/password` | `handlePutUserPassword` |
| GET | `/api/config` | `handleGetConfig` |
| GET | `/api/system/network` | `handleGetSystemNetwork` |
| GET | `/api/system/info` | `handleGetSystemInfo` |
| GET | `/api/system/resources` | `handleGetSystemResources` |
| GET | `/api/system/time` | `handleGetSystemTime` |
| GET | `/api/hmi/tags` | `handleGetHmiTags` |
| GET | `/api/hmi/tags/:arg` | `handleGetHmiTag` |
| GET | `/api/hmi/values` | `handleGetHmiValues` |
| POST | `/api/hmi/eval` | `handlePostHmiEval` |
| GET | `/api/hmi/project` | `handleGetHmiProject` |
| GET | `/api/hmi/screens/:arg` | `handleGetHmiScreen` |
| GET | `/api/trend/config` | `handleGetTrendConfig` |
| GET | `/api/tfile/status` | `handleGetTfileStatus` |
| GET | `/api/tfile/files` | `handleGetTfileFiles` |
| GET | `/api/tfile/header` | `handleGetTfileHeader` |
| GET | `/api/tfile/latest` | `handleGetTfileLatest` |
| GET | `/api/tfile/sample` | `handleGetTfileSample` |

### RequiredRole::ManagerOrAbove — Manager 또는 Admin

| 메서드 | 경로 | 핸들러 |
|---|---|---|
| POST | `/api/polling/start` | `handleStartPolling` |
| POST | `/api/polling/stop` | `handleStopPolling` |
| POST | `/api/devices` | `handlePostDevice` |
| PUT | `/api/devices/:arg` | `handlePutDevice` |
| DELETE | `/api/devices/:arg` | `handleDeleteDevice` |
| POST | `/api/devices/:arg/registers` | `handlePostRegister` |
| PUT | `/api/registers/:arg` | `handlePutRegister` |
| DELETE | `/api/registers/:arg` | `handleDeleteRegister` |
| POST | `/api/registers/:arg/write` | `handleWriteRegister` |
| PUT | `/api/config/network` | `handlePutConfigNetwork` (폐지, 항상 410) |
| PUT | `/api/config/serial` | `handlePutConfigSerial` |
| PUT | `/api/system/language` | `handlePutSystemLanguage` |
| POST | `/api/hmi/tags` | `handlePostHmiTag` |
| PUT | `/api/hmi/tags/:arg` | `handlePutHmiTag` |
| DELETE | `/api/hmi/tags/:arg` | `handleDeleteHmiTag` |
| POST | `/api/hmi/write` | `handlePostHmiWrite` |
| PUT | `/api/hmi/project` | `handlePutHmiProject` |
| POST | `/api/hmi/screens` | `handlePostHmiScreen` |
| GET | `/api/hmi/export` | `handleGetHmiExport` |
| POST | `/api/hmi/import/validate` | `handlePostHmiImport` |
| POST | `/api/hmi/import/apply` | `handlePostHmiImport` |
| PUT | `/api/hmi/screens/:arg` | `handlePutHmiScreen` |
| DELETE | `/api/hmi/screens/:arg` | `handleDeleteHmiScreen` |
| PUT | `/api/trend/config` | `handlePutTrendConfig` |
| POST | `/api/tfile/start` | `handlePostTfileStart` |
| POST | `/api/tfile/stop` | `handlePostTfileStop` |
| DELETE | `/api/tfile/files/:arg` | `handleDeleteTfileFile` |

### RequiredRole::AdminOnly — Admin 전용

| 메서드 | 경로 | 핸들러 |
|---|---|---|
| POST | `/api/users` | `handlePostUser` |
| GET | `/api/users/login-history` | `handleGetLoginHistory` |
| DELETE | `/api/users/login-history` | `handleDeleteLoginHistory` |
| GET | `/api/users/security-policy` | `handleGetSecurityPolicy` |
| PUT | `/api/users/security-policy` | `handlePutSecurityPolicy` |
| DELETE | `/api/users/:arg` | `handleDeleteUser` |
| PUT | `/api/users/:arg` | `handlePutUser` |
| PUT | `/api/users/:arg/status` | `handlePutUserStatus` |
| POST | `/api/config/reset` | `handlePostConfigReset` |
| PUT | `/api/config/system` | `handlePutConfigSystem` |
| PUT | `/api/config/modbus-server` | `handlePutConfigModbusServer` |
| POST | `/api/system/restart` | `handlePostRestart` |
| GET | `/api/maintenance/backup` | `handleGetBackup` |
| POST | `/api/maintenance/restore/validate` | `handleRestoreValidate` |
| POST | `/api/maintenance/restore/apply` | `handleRestoreApply` |
| POST | `/api/maintenance/factory-reset` | `handlePostFactoryReset` |
| PUT | `/api/system/ntp` | `handlePutSystemNtp` |
| PUT | `/api/system/timezone` | `handlePutSystemTimezone` |
| PUT | `/api/system/time` | `handlePutSystemTime` |
| PUT | `/api/system/network` | `handlePutSystemNetwork` (저장 뒤 재부팅) |
| GET | `/api/system/firmware` | `handleGetFirmware` |
| POST | `/api/system/firmware` | `handlePostFirmware` |
| DELETE | `/api/system/firmware` | `handleDeleteFirmware` |
| POST | `/api/system/firmware/apply` | `handlePostFirmwareApply` (적용 표시 뒤 재부팅) |

### 인증 불필요

| 메서드 | 경로 | 핸들러 |
|---|---|---|
| POST | `/api/login` | `handleLogin` |
| POST | `/api/logout` | `handleLogout` |
| GET | `/api/system/language` | `handleGetSystemLanguage` |
