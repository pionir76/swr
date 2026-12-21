# 3. 설치와 배선

## 3.1 설치 환경

| 항목 | 조건 |
|---|---|
| 사용 온도 | 10~50℃ |
| 사용 습도 | 20~90% RH (이슬이 맺히지 않을 것) |
| 설치 장소 | 실내 제어반 안. 먼지, 물, 기름, 부식성 가스, 직사광선이 닿지 않는 곳 |

> **주의**
> - 제품의 통풍구를 막지 마십시오. 주변에 열이 많이 나는 기기가 있으면 간격을 띄우십시오.
> - 인버터, 전자 접촉기 같은 잡음원과 떨어뜨려 설치하십시오.

## 3.2 설치 방법

> **자료 필요**
> 외형 치수, 설치 방식(DIN 레일 등), 설치 간격이 필요합니다.

## 3.3 전원 연결

정격 전압은 **24V DC**입니다.

> **경고**
> 전원 배선은 전원을 끈 상태에서 하고, 극성을 확인한 뒤 전원을 넣으십시오.

> **자료 필요**
> 전원 단자 위치와 극성, 권장 전선 굵기, 소비 전력이 필요합니다.

전원을 넣으면 전원 램프가 켜지고, 약 20초 뒤 NG·OK 램프가 함께 3번 깜빡입니다. 웹 화면에는 전원을 넣고 약 40초 뒤부터 접속할 수 있습니다.

## 3.4 RS-485 배선

<figure class="fig diagram">
<svg viewBox="0 0 760 305" width="96%" font-family="Malgun Gothic, sans-serif" font-size="13">
<g stroke-width="2" fill="none">
<path d="M150,80 H620" stroke="#1463c4"/><path d="M150,105 H660" stroke="#b86200"/><path d="M150,130 H700" stroke="#5b6776"/>
<rect x="20" y="30" width="140" height="140" rx="6" fill="#0e2238" stroke="none"/>
<text x="90" y="52" text-anchor="middle" fill="#fff" font-weight="700" stroke="none">SWR100</text>
<text x="90" y="160" text-anchor="middle" fill="#9fb6d1" font-size="11.5" stroke="none">RS-485 단자 (윗면)</text>
<g fill="#fff" stroke="none" font-size="12.5" text-anchor="end"><text x="134" y="84.5">TX</text><text x="134" y="109.5">RX</text><text x="134" y="134.5">SG</text></g>
<g fill="#fff"><circle cx="150" cy="80" r="6" stroke="#1463c4"/><circle cx="150" cy="105" r="6" stroke="#b86200"/><circle cx="150" cy="130" r="6" stroke="#5b6776"/></g>
<rect x="230" y="210" width="140" height="84" rx="6" fill="#f3f6fa" stroke="#c5ceda"/>
<g font-size="11.5" text-anchor="middle" fill="#17202b"><text x="260" y="236">(+)</text><text x="300" y="236">(−)</text><text x="340" y="236">SG</text></g>
<text x="300" y="262" text-anchor="middle" font-weight="700" fill="#17202b">장비 1</text><text x="300" y="280" text-anchor="middle" fill="#5b6776" font-size="12">국번 1</text>
<path d="M260,80 V210" stroke="#1463c4"/><path d="M300,105 V210" stroke="#b86200"/><path d="M340,130 V210" stroke="#5b6776"/>
<circle cx="260" cy="80" r="3.5" fill="#1463c4" stroke="none"/><circle cx="300" cy="105" r="3.5" fill="#b86200" stroke="none"/><circle cx="340" cy="130" r="3.5" fill="#5b6776" stroke="none"/>
<g fill="#fff"><circle cx="260" cy="210" r="6" stroke="#1463c4"/><circle cx="300" cy="210" r="6" stroke="#b86200"/><circle cx="340" cy="210" r="6" stroke="#5b6776"/></g>
<rect x="410" y="210" width="140" height="84" rx="6" fill="#f3f6fa" stroke="#c5ceda"/>
<g font-size="11.5" text-anchor="middle" fill="#17202b"><text x="440" y="236">(+)</text><text x="480" y="236">(−)</text><text x="520" y="236">SG</text></g>
<text x="480" y="262" text-anchor="middle" font-weight="700" fill="#17202b">장비 2</text><text x="480" y="280" text-anchor="middle" fill="#5b6776" font-size="12">국번 2</text>
<path d="M440,80 V210" stroke="#1463c4"/><path d="M480,105 V210" stroke="#b86200"/><path d="M520,130 V210" stroke="#5b6776"/>
<circle cx="440" cy="80" r="3.5" fill="#1463c4" stroke="none"/><circle cx="480" cy="105" r="3.5" fill="#b86200" stroke="none"/><circle cx="520" cy="130" r="3.5" fill="#5b6776" stroke="none"/>
<g fill="#fff"><circle cx="440" cy="210" r="6" stroke="#1463c4"/><circle cx="480" cy="210" r="6" stroke="#b86200"/><circle cx="520" cy="210" r="6" stroke="#5b6776"/></g>
<rect x="590" y="210" width="140" height="84" rx="6" fill="#f3f6fa" stroke="#c5ceda"/>
<g font-size="11.5" text-anchor="middle" fill="#17202b"><text x="620" y="236">(+)</text><text x="660" y="236">(−)</text><text x="700" y="236">SG</text></g>
<text x="660" y="262" text-anchor="middle" font-weight="700" fill="#17202b">장비 n</text><text x="660" y="280" text-anchor="middle" fill="#5b6776" font-size="12">국번 n</text>
<path d="M620,80 V210" stroke="#1463c4"/><path d="M660,105 V210" stroke="#b86200"/><path d="M700,130 V210" stroke="#5b6776"/>
<circle cx="620" cy="80" r="3.5" fill="#1463c4" stroke="none"/><circle cx="660" cy="105" r="3.5" fill="#b86200" stroke="none"/><circle cx="700" cy="130" r="3.5" fill="#5b6776" stroke="none"/>
<g fill="#fff"><circle cx="620" cy="210" r="6" stroke="#1463c4"/><circle cx="660" cy="210" r="6" stroke="#b86200"/><circle cx="700" cy="210" r="6" stroke="#5b6776"/></g>
<ellipse cx="197" cy="105" rx="10" ry="42" stroke="#5b6776" stroke-width="1.5"/>
<path d="M197,63 V46" stroke="#5b6776" stroke-width="1.2"/>
</g>
<text x="176" y="38" text-anchor="start" fill="#5b6776" font-size="12">실드된 통신 케이블</text>
</svg>
<figcaption>RS-485 배선 (한 줄로 이어 연결)</figcaption>
</figure>

- SWR100의 RS-485 단자는 제품 윗면에 있는 3핀 단자(TX, RX, SG)입니다.
- 장비들을 **한 줄로 이어서**(멀티드롭) 연결합니다. SWR100의 TX는 각 장비의 (+) 단자에, RX는 (−) 단자에, SG는 SG 단자에 연결합니다.

| 핀 | 신호명 | 연결할 장비 단자 |
|---|---|---|
| TX | 송수신 데이터 (+) | (+) |
| RX | 송수신 데이터 (−) | (−) |
| SG | 시그널 그라운드 | SG |

- 같은 버스의 장비는 **국번이 서로 달라야** 하고, **통신 속도·데이터 비트·패리티·정지 비트가 모두 같아야** 합니다. SWR100 쪽 설정은 14.2절을 보십시오.
- 한 버스에는 여러 프로토콜의 장비를 함께 연결할 수 있습니다. 프로토콜은 장비마다 지정합니다(6.2절).

> **주의**
> **한 RS-485 버스에 마스터는 하나만** 연결할 수 있습니다. 같은 선에 다른 SWR100이나 다른 마스터(PC, PLC)를 함께 연결하면 응답이 깨져 통신이 되지 않습니다.

| 항목 | 설정 범위 | 출고 기본값 |
|---|---|---|
| 통신 속도 | 9600, 19200, 38400, 57600, 115200bps | 9600bps |
| 데이터 비트 | 7, 8 | 8 |
| 패리티 | 없음(none), 짝수(even), 홀수(odd) | 없음 |
| 정지 비트 | 1, 2 | 1 |

> **자료 필요**
> TX·RX 핀과 장비의 (+)·(−) 단자의 대응(극성), 핀 번호와 배열, 종단 저항(내장 여부, 설정 방법), 권장 케이블, 실드 접지 방법, 최대 배선 길이가 필요합니다.

## 3.5 이더넷 연결

<figure class="fig diagram">
<svg viewBox="0 0 720 230" width="92%" font-family="Malgun Gothic, sans-serif" font-size="13">
<rect x="290" y="30" width="140" height="170" rx="8" fill="#0e2238"/><text x="360" y="58" text-anchor="middle" fill="#fff" font-weight="700">SWR100</text>
<rect x="305" y="76" width="110" height="44" rx="4" fill="#1b3a5e"/><text x="360" y="94" text-anchor="middle" fill="#fff" font-size="12">필드 포트</text><text x="360" y="111" text-anchor="middle" fill="#9fb6d1" font-size="11">192.168.0.150</text>
<rect x="305" y="138" width="110" height="44" rx="4" fill="#1b3a5e"/><text x="360" y="156" text-anchor="middle" fill="#fff" font-size="12">서비스 포트</text><text x="360" y="173" text-anchor="middle" fill="#9fb6d1" font-size="11">192.168.1.150</text>
<rect x="20" y="52" width="180" height="92" rx="6" fill="#f3f6fa" stroke="#c5ceda"/><text x="110" y="76" text-anchor="middle" font-weight="700">현장망 192.168.0.x</text>
<text x="110" y="98" text-anchor="middle" fill="#5b6776" font-size="12">Modbus TCP 장비</text><text x="110" y="116" text-anchor="middle" fill="#5b6776" font-size="12">PC-Link SUM TCP 장비</text><text x="110" y="134" text-anchor="middle" fill="#5b6776" font-size="12">NTP 서버, 게이트웨이</text>
<rect x="520" y="114" width="180" height="92" rx="6" fill="#f3f6fa" stroke="#c5ceda"/><text x="610" y="138" text-anchor="middle" font-weight="700">상위망 192.168.1.x</text>
<text x="610" y="160" text-anchor="middle" fill="#5b6776" font-size="12">SCADA · HMI</text><text x="610" y="178" text-anchor="middle" fill="#5b6776" font-size="12">유지보수용 PC</text>
<path d="M200,98 H305" stroke="#1463c4" stroke-width="2"/><path d="M415,160 H520" stroke="#1463c4" stroke-width="2"/>
</svg>
<figcaption>이더넷 연결 예 (출고 기본 주소)</figcaption>
</figure>

- 필드 포트에는 현장 장비가 있는 망을, 서비스 포트에는 상위 시스템이나 PC를 연결합니다.
- **두 포트는 반드시 서로 다른 대역(서브넷)으로** 구성합니다. 같은 대역으로 두면 통신이 끊기는 문제가 생기며, 웹 화면에서도 같은 대역으로는 저장할 수 없습니다.
- 주소는 고정 IP만 쓸 수 있습니다. 자동 할당(DHCP)은 지원하지 않습니다.
- 포트 주소는 웹 화면에서 바꿉니다(14.1절).
- 장비가 한 대뿐이면 스위칭 허브 없이 랜선으로 바로 연결해도 됩니다.

> **참고**
> 처음 설정할 때는 PC를 서비스 포트(아래쪽)에 연결하는 것을 권합니다. 필드 포트 쪽 배선이나 주소를 바꾸는 동안에도 접속이 유지됩니다.
