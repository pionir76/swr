# 1. 제품 소개

## 1.1 SWR100 개요

SWR100은 현장 장비의 데이터를 모아 웹 화면과 Modbus TCP로 제공하는 **통신 변환 게이트웨이**입니다.

- 현장 장비를 최대 10대, 레지스터를 최대 500개까지 연결해 수집합니다.
- <strong>[RS-485 단자]</strong> 1개와 이더넷 포트 2개(필드, 서비스)로 현장 장비와 상위 시스템을 함께 연결합니다.
- Modbus RTU·ASCII·TCP와 삼원테크 전용 프로토콜(PC-Link, PC-Link SUM)을 지원합니다. 프로토콜이 다른 장비도 한 대에 섞어 연결할 수 있습니다.
- PC에 따로 프로그램을 설치하지 않고 웹 브라우저만으로 설정하고 모니터링합니다.
- 상위 시스템(SCADA, HMI, PLC)과는 Modbus TCP로 통신합니다. 모든 값에 통합 주소가 붙으므로 상위 시스템은 장비의 프로토콜과 상관없이 값을 읽고 쓸 수 있습니다.
- 필요한 레지스터만 선택하여 등록합니다. 주소가 이어진 레지스터는 한 번에 묶어 읽어 수집 시간을 줄입니다.
- 최대 16개 값을 1~60초 주기로 기록하는 트렌드 기능이 있습니다. 파일 하나에 최대 1GB, 1초 주기로 약 1년 치를 기록합니다.
- 수집한 값을 그래픽 화면으로 보고 조작하는 HMI 화면을 최대 10개까지 만들 수 있습니다.
- 장비의 통신 이상을 스스로 감지해 전면 램프와 화면, 로그로 알립니다.
- 사용자를 관리자·매니저·일반사용자 세 등급으로 나누어 쓸 수 있는 기능을 제한합니다.
- 설정 백업·복원과 펌웨어 업데이트를 웹 화면에서 처리합니다.

![SWR100](SWR100.png "plain w50")

## 1.2 시스템 구성

<figure class="fig diagram">
<svg viewBox="0 0 760 330" width="100%" font-family="Malgun Gothic, sans-serif" font-size="13">
<defs><marker id="ar" markerWidth="8" markerHeight="8" refX="7" refY="4" orient="auto-start-reverse"><path d="M0,0 L8,4 L0,8 z" fill="#1463c4"/></marker></defs>
<text x="110" y="20" text-anchor="middle" font-weight="700" fill="#0e2238">현장 장비 (수집)</text>
<text x="380" y="20" text-anchor="middle" font-weight="700" fill="#0e2238">SWR100</text>
<text x="650" y="20" text-anchor="middle" font-weight="700" fill="#0e2238">상위 (제공)</text>
<rect x="20" y="40" width="180" height="110" rx="6" fill="#f3f6fa" stroke="#c5ceda"/>
<text x="110" y="62" text-anchor="middle" font-weight="700">RS-485 장비</text>
<text x="110" y="84" text-anchor="middle" fill="#5b6776" font-size="12">Modbus RTU · ASCII</text>
<text x="110" y="102" text-anchor="middle" fill="#5b6776" font-size="12">PC-Link · PC-Link SUM</text>
<text x="110" y="132" text-anchor="middle" fill="#5b6776" font-size="12">온도조절기, 기록계 …</text>
<rect x="20" y="180" width="180" height="110" rx="6" fill="#f3f6fa" stroke="#c5ceda"/>
<text x="110" y="202" text-anchor="middle" font-weight="700">이더넷 장비</text>
<text x="110" y="224" text-anchor="middle" fill="#5b6776" font-size="12">Modbus TCP</text>
<text x="110" y="242" text-anchor="middle" fill="#5b6776" font-size="12">PC-Link SUM TCP</text>
<text x="110" y="272" text-anchor="middle" fill="#5b6776" font-size="12">PLC, 컨트롤러 …</text>
<rect x="290" y="40" width="180" height="250" rx="8" fill="#0e2238"/>
<rect x="305" y="60" width="150" height="34" rx="4" fill="#1b3a5e"/><text x="380" y="82" text-anchor="middle" fill="#fff">데이터 수집 (폴링)</text>
<rect x="305" y="104" width="150" height="34" rx="4" fill="#1b3a5e"/><text x="380" y="126" text-anchor="middle" fill="#fff">레지스터 테이블</text>
<rect x="305" y="148" width="150" height="34" rx="4" fill="#1b3a5e"/><text x="380" y="170" text-anchor="middle" fill="#fff">트렌드 기록</text>
<rect x="305" y="192" width="150" height="34" rx="4" fill="#1b3a5e"/><text x="380" y="214" text-anchor="middle" fill="#fff">웹 서버 · HMI</text>
<rect x="305" y="236" width="150" height="34" rx="4" fill="#1b3a5e"/><text x="380" y="258" text-anchor="middle" fill="#fff">Modbus TCP 서버</text>
<rect x="560" y="40" width="180" height="110" rx="6" fill="#f3f6fa" stroke="#c5ceda"/>
<text x="650" y="62" text-anchor="middle" font-weight="700">웹 브라우저 (PC)</text>
<text x="650" y="84" text-anchor="middle" fill="#5b6776" font-size="12">실시간 값 · 트렌드 · HMI</text>
<text x="650" y="102" text-anchor="middle" fill="#5b6776" font-size="12">장비 등록 · 설정</text>
<rect x="560" y="180" width="180" height="110" rx="6" fill="#f3f6fa" stroke="#c5ceda"/>
<text x="650" y="202" text-anchor="middle" font-weight="700">상위 시스템</text>
<text x="650" y="224" text-anchor="middle" fill="#5b6776" font-size="12">SCADA · HMI</text>
<text x="650" y="242" text-anchor="middle" fill="#5b6776" font-size="12">Modbus TCP 마스터</text>
<line x1="207" y1="95" x2="283" y2="95" stroke="#1463c4" stroke-width="2" marker-end="url(#ar)" marker-start="url(#ar)"/>
<text x="245" y="87" text-anchor="middle" fill="#1463c4" font-size="12">RS-485</text>
<line x1="207" y1="235" x2="283" y2="235" stroke="#1463c4" stroke-width="2" marker-end="url(#ar)" marker-start="url(#ar)"/>
<text x="245" y="227" text-anchor="middle" fill="#1463c4" font-size="12">필드 포트</text>
<line x1="477" y1="95" x2="553" y2="95" stroke="#1463c4" stroke-width="2" marker-end="url(#ar)" marker-start="url(#ar)"/>
<text x="515" y="87" text-anchor="middle" fill="#1463c4" font-size="12">HTTP</text>
<line x1="477" y1="235" x2="553" y2="235" stroke="#1463c4" stroke-width="2" marker-end="url(#ar)" marker-start="url(#ar)"/>
<text x="515" y="227" text-anchor="middle" fill="#1463c4" font-size="12">Modbus TCP</text>
<text x="515" y="318" text-anchor="middle" fill="#5b6776" font-size="12">서비스 포트 또는 필드 포트</text>
</svg>
<figcaption>시스템 구성</figcaption>
</figure>

| 구간 | 연결 |
|---|---|
| 현장 쪽 (수집) | <strong>[RS-485 단자]</strong>: Modbus RTU·ASCII, PC-Link, PC-Link SUM 장비<br><strong>[필드 포트]</strong>: Modbus TCP, PC-Link SUM TCP 장비 |
| 상위 쪽 (제공) | <strong>[서비스 포트]</strong> 또는 <strong>[필드 포트]</strong>: 웹 브라우저, 상위 시스템(Modbus TCP 마스터) |

## 1.3 주요 기능

| 기능 | 내용 |
|---|---|
| 데이터 수집 | 장비 최대 10대, 레지스터 최대 500개를 주기적으로 읽습니다. 주소가 이어진 레지스터는 한 번에 묶어 읽어 통신 횟수를 줄입니다. |
| 실시간 모니터링 | 웹 화면에서 모든 값을 실시간으로 보고, 쓰기 가능한 레지스터에 값을 씁니다. |
| 트렌드 기록 | 최대 16개 값을 1~60초 주기로 기록하고 그래프로 조회합니다. 파일 하나에 최대 1GB, 약 1년 치를 기록합니다(기록 주기 1초일 때). |
| HMI 화면 | 수집한 값을 그래픽 화면으로 꾸며서 보고 조작합니다. |
| Modbus TCP 서버 | 상위 시스템이 통합 주소로 값을 읽고 씁니다. 프로토콜이 다른 장비도 Modbus TCP 하나로 묶어 제공합니다. |
| 사용자 관리 | 관리자·매니저·일반사용자 세 등급으로 쓸 수 있는 기능을 나눕니다. |
| 유지보수 | 설정 백업·복원, 펌웨어 업데이트, 시스템 로그를 웹 화면에서 처리합니다. |

## 1.4 지원 프로토콜

| 프로토콜 | 연결 | 비고 |
|---|---|---|
| Modbus RTU | RS-485 | |
| Modbus ASCII | RS-485 | |
| Modbus TCP | 이더넷 | |
| PC-Link | RS-485 | 삼원테크 전용 프로토콜 |
| PC-Link SUM | RS-485, 이더넷(TCP) | 삼원테크 전용 프로토콜 |

자세한 내용은 부록 C를 참조하십시오.

## 1.5 제품과 부속품 확인

포장을 연 뒤 아래 구성품이 모두 들어 있는지 확인하십시오. 파손된 것이나 빠진 것이 있으면 구입처나 당사 영업부로 연락해 주십시오.

<div class="parts-box">
<div class="part"><div class="part-label">본체 (SWR100)</div><div class="part-img tall"><img src="../assets/swr100-iso.svg" alt="SWR100 본체"></div></div>
<div class="part-col">
<div class="part"><div class="part-label">부속품</div>
<div class="part-img"><img src="../assets/part-cable.svg" alt="RS-485 통신 케이블"></div><div class="part-note">RS-485 통신 케이블</div>
<div class="part-img"><img src="../assets/part-stopper.svg" alt="엔드바"></div><div class="part-note">엔드바</div>
<div class="part-note part-text">사용 설명서</div>
</div>
</div>
</div>
