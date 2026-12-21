# 2. 각 부의 명칭과 기능

## 2.1 외형과 각 부의 명칭

<figure class="fig diagram">
<svg viewBox="0 0 700 380" width="88%" font-family="Malgun Gothic, sans-serif" font-size="13">
<rect x="250" y="10" width="200" height="360" rx="10" fill="#2b3138" stroke="#14181d" stroke-width="2"/>
<rect x="262" y="24" width="176" height="96" rx="5" fill="#0b8457"/>
<circle cx="322" cy="52" r="8" fill="#f0b400" stroke="#111"/><circle cx="378" cy="52" r="8" fill="#e5392b" stroke="#111"/>
<circle cx="322" cy="88" r="8" fill="#e5392b" stroke="#111"/><circle cx="378" cy="88" r="8" fill="#27b860" stroke="#111"/>
<rect x="300" y="138" width="100" height="56" rx="4" fill="#c9cdd2" stroke="#111"/><rect x="318" y="152" width="64" height="30" fill="#14181d"/>
<rect x="300" y="200" width="100" height="56" rx="4" fill="#c9cdd2" stroke="#111"/><rect x="318" y="214" width="64" height="30" fill="#14181d"/>
<circle cx="350" cy="282" r="6" fill="#14181d" stroke="#8a929b"/>
<rect x="300" y="306" width="100" height="50" rx="3" fill="#6c737b" stroke="#111"/>
<circle cx="320" cy="331" r="8" fill="#b9bec4" stroke="#111"/><circle cx="350" cy="331" r="8" fill="#b9bec4" stroke="#111"/><circle cx="380" cy="331" r="8" fill="#b9bec4" stroke="#111"/>
<g stroke="#1463c4" stroke-width="1.3" fill="none">
<path d="M314,52 H200"/><path d="M314,88 H200"/><path d="M386,52 H500"/><path d="M386,88 H500"/>
<path d="M400,166 H500"/><path d="M400,228 H500"/><path d="M344,282 H200"/><path d="M400,331 H500"/>
</g>
<g fill="#0e2238">
<text x="192" y="56" text-anchor="end">① 시리얼 통신 램프</text>
<text x="192" y="92" text-anchor="end">② 전원 램프</text>
<text x="508" y="56">③ NG 램프 (빨강)</text>
<text x="508" y="92">④ OK 램프 (초록)</text>
<text x="508" y="170">⑤ 필드 포트 (위쪽)</text>
<text x="508" y="232">⑥ 서비스 포트 (아래쪽)</text>
<text x="192" y="286" text-anchor="end">⑦ 리셋 스위치</text>
<text x="508" y="335">⑧ RS-485 단자</text>
</g>
</svg>
<figcaption>전면 각 부의 이름 (개념도)</figcaption>
</figure>

| 번호 | 명칭 | 기능 |
|:-:|---|---|
| ① | <strong>[시리얼 통신 램프]</strong> | RS-485로 데이터를 주고받을 때 깜빡입니다. |
| ② | <strong>[전원 램프]</strong> | 전원이 들어오면 켜집니다. |
| ③ | <strong>[NG 램프]</strong> (빨강) | 통신 경보가 난 장비가 있으면 켜집니다. |
| ④ | <strong>[OK 램프]</strong> (초록) | 모든 장비와 정상으로 통신하면 켜집니다. |
| ⑤ | <strong>[필드 포트]</strong> | 현장 장비(이더넷)와 연결하는 포트입니다. |
| ⑥ | <strong>[서비스 포트]</strong> | 상위 시스템이나 유지보수 및 웹 접속 모니터링 PC와 연결하는 포트입니다. |
| ⑦ | <strong>[리셋 스위치]</strong> | 5초 동안 누르면 두 포트의 주소를 출고 기본값으로 복원합니다. |
| ⑧ | <strong>[RS-485 단자]</strong> | 현장 장비(RS-485)와 연결하는 단자입니다. |

> **자료 필요**
> 위 그림은 사양서의 설명으로 그린 개념도입니다. 실제 제품의 외형도나 사진으로 바꿔야 합니다. 받은 제품 이미지(표지와 1장)는 램프가 3개(PWR, STA, ERR)이고 포트 표기가 LAN1·LAN2여서, 사양서(램프 4개, 필드·<strong>[서비스 포트]</strong>)와 다릅니다. 어느 쪽이 양산품과 같은지 확인이 필요합니다.

## 2.2 전면 램프

전면에 램프 4개가 있습니다. <strong>[NG 램프]</strong>·<strong>[OK 램프]</strong>는 통신 상태를 표시합니다.

### NG·OK 램프의 상태

| 상태 | <strong>[NG 램프]</strong> (빨강) | <strong>[OK 램프]</strong> (초록) |
|---|---|---|
| 제품이 켜진 직후 | 두 램프가 함께 3번 깜빡임 (0.3초 간격) | 함께 깜빡임 |
| 폴링 중이고 모든 장비가 정상 | 꺼짐 | **켜짐** |
| 폴링 중이고 통신 경보가 난 장비가 하나라도 있음 | **켜짐** | 꺼짐 |
| 폴링 정지 | 꺼짐 | 꺼짐 |
| 상위 시스템(Modbus TCP 마스터)에 응답 | 변화 없음 | 짧게 깜빡임 |
| <strong>[리셋 스위치]</strong>로 네트워크 초기화를 시작 | 두 램프가 함께 3번 빠르게 깜빡인 뒤 꺼짐 | 함께 깜빡임 |

- 통신 경보는 한 장비가 **연속으로 3번** 응답하지 않으면 납니다. 경보가 난 장비가 한 번이라도 응답하면 바로 정상으로 돌아옵니다.
- **사용 안 함**(비활성)으로 둔 장비는 램프 판단에서 빠집니다.
- 사용 중인 장비가 하나도 없으면 폴링이 정지 상태이므로 두 램프 모두 꺼집니다.

## 2.3 리셋 스위치

<strong>[리셋 스위치]</strong>는 **네트워크 초기화**에 사용합니다.

1. <strong>[리셋 스위치]</strong>를 **5초 동안** 누릅니다.
2. <strong>[NG 램프]</strong>·<strong>[OK 램프]</strong>가 함께 3번 빠르게 깜빡이면 손을 뗍니다.
3. 약 2초 뒤 제품이 재부팅합니다(약 40초 소요).

| 구분 | 내용 |
|---|---|
| 기본값으로 돌아가는 것 | 두 포트의 IP 주소, 서브넷, 게이트웨이, DNS |
| 그대로 남는 것 | 장비, 레지스터, 사용자, HMI, 트렌드 기록, 로그, 그 밖의 모든 설정 |

- 5초가 되기 전에 손을 떼면 동작하지 않습니다.
- 제품이 켜질 때 스위치가 이미 눌려 있으면 동작하지 않습니다.
- 공장 초기화는 웹 화면에서 합니다(15.3절).

## 2.4 통신 포트

| 포트 | 위치 | 출고 기본 주소 | 용도 |
|---|---|---|---|
| <strong>[필드 포트]</strong> | 위쪽 RJ45 | `192.168.0.150` / 24<br>게이트웨이 `192.168.0.1` | 현장 장비(Modbus TCP 등), 현장망, 시각 동기(NTP) |
| <strong>[서비스 포트]</strong> | 아래쪽 RJ45 | `192.168.1.150` / 24<br>게이트웨이 없음 | 상위 시스템, 유지보수 및 웹 접속 모니터링 PC |
| RS-485 | 단자대 | 9600bps, 8비트, 패리티 없음, 정지 1비트 | 현장 장비(Modbus RTU·ASCII, PC-Link) |

- 두 이더넷 포트는 **서로 독립된 포트**입니다(스위칭 허브 기능 없음).
- 두 포트 모두 10/100Mbps입니다.
- 웹 화면과 Modbus TCP 서버는 두 포트 어느 쪽으로도 접속할 수 있습니다.

## 2.5 단자 배열

> **자료 필요**
> <strong>[전원 단자]</strong>와 <strong>[RS-485 단자]</strong>의 배열도(핀 이름, 극성)가 필요합니다. 받은 제품 이미지에는 <strong>[RS-485 단자]</strong>가 A(+), B(−), SG로 표기돼 있고 <strong>[전원 단자]</strong>는 보이지 않습니다.
