# HMP Combat 작업 참고 (사람/AI 공용)

## 환경
- Skyrim SE 1.7.104, SKSE 2.3.1, Address Library v5
- CommonLibSSE-NG (alandtse) 커밋 4ed481641, SKSE Menu Framework 3 헤더(build.ps1 이 내려받음)
- 빌드: 사용자가 GitHub 웹에 업로드 -> Actions. 작업 환경에서는 컴파일 불가(Windows 필요)
- 사용자 환경에서 freeflow combat 과 함께 쓰면 일반 공격이 최대 체력의 15% 로 들어감(해당 모드와의 호환 문제)

## 파일
| 파일 | 역할 |
|---|---|
| src/Combat.cpp | 뒤잡/앞잡, 패링, 그로기, 훅 설치 |
| src/Effects.cpp | 사운드 선택, 스파크, 블러, 카메라, 히트스톱 |
| src/Sound.cpp | waveOut WAV 재생 (PCH 제외) |
| src/Rewards.cpp | 회복/소모/방패 반사 |
| src/Guard.cpp | 즉사 차단 조건, 비정상 피해 보호(기본 끔) |
| src/Diag.cpp | KillImpl 훅(즉사 차단), 진단 로그(기본 끔) |
| src/Settings.* / Menu.cpp | INI 와 메뉴 |
| dist/ | 결과물에 그대로 담김 (INI, 사운드) |

## 로그로 확인된 사실 (바꾸기 전에 확인)
1. 페어 모션: 배우 위치/방향은 SetupSpecialIdle 전에 맞춘다. 후에 옮기면 KillMoveStart 가 0.03초 -> 3.09초로 늦어짐
2. 킬무브는 시작 약 0.4초에 KillImpl(damage=0) 을 직접 호출. 보호 대상은 차단
3. ShortA 의 즉사는 essential 플래그로 막히지 않았음
4. 재생 직전 IdleForceDefaultState -> 첫 시도 거부. NPC 가 공격을 멈춘 원인으로도 의심
5. 무릎 꿇기(BleedOut) 상태의 대상은 페어 모션 거부(약 1.2초 지연) -> 서서 비틀거림 사용
6. 바닐라 paired hkx 주석에는 KillActor 가 없음
7. HitData.totalDamage 는 실제 타격보다 훨씬 크게 나온 경우가 있음
8. RestoreActorValue 2인자 선언으로는 피해가 적용되지 않음 -> vtable 06 직접 호출
9. AttackBlockHandler vtable 훅은 호출되지 않음 -> PlayerControls 훅

## 미확인 / 남은 문제
- NPC 와 초근접으로 비빌 때 3인칭 카메라 흔들림 (모드를 끄면 없음, 원인 미확인. [Diagnostics] bHook* 로 분리 시험 가능)
- 블러의 흰 화면 제거(트랙 바꿔치기), 히트스톱(공격 속도 변수), 막힌 NPC 풀기: 게임 확인 결과 없음
- 패링 후 그로기 지연 0초: 앞잡 첫 시도가 거부되면 fGroggyAnimDelay 를 올려 볼 것
- Valhalla Combat / Elden Counter 호환 패치는 미착수 (사용자가 나중에 요청 예정)

## 사용자 요구 (유지할 것)
- 뒤잡 x5, 앞잡 x3, 킬무브만 사용(강공격 대체 없음). 한손검/단검 뒤잡은 허리 찌르기, 앞잡은 ShortB/ShortD
- 표기는 '뒤잡/앞잡', 알림 문구 없음, 회복 이펙트 없음, 메뉴는 기능별 분류
- 말한 것 외에는 바꾸지 말 것. 슬라이더 항목은 권장 수치를 알려 줄 것
- 수정본은 낱개 파일이 아니라 전체 소스(zip)에 반영해서 전달
- 완성 후 최적화 예정

## 수정 시 주의
- 설정 추가 절차는 Settings.h 의 주석 참고. 사용자의 설치 INI 가 기본값보다 우선한다
- 액터/액터베이스에 플래그를 남기면 ReleaseAll/Reset 에서 반드시 되돌린다
