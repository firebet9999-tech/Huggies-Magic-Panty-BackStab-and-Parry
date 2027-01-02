# HMP Combat 작업 참고 (사람/AI 공용)

## 환경
- Skyrim SE 1.7.104, SKSE 2.3.1, Address Library v5
- CommonLibSSE-NG (alandtse) 커밋 4ed481641, SKSE Menu Framework 3 헤더(build.ps1 이 내려받음)
- 빌드: 사용자가 GitHub 웹에 업로드 -> Actions. 작업 환경에서는 컴파일 불가(Windows 필요)
- 사용자 환경에서 freeflow combat 과 함께 쓰면 일반 공격이 최대 체력의 15% 로 들어감(해당 모드와의 호환 문제)

## 현재 모션 방식 (바닐라 킬무브 방식은 폐기)
- Animation Injector(AI, github.com/skypia0147-dev/Animation-Injector)가 필수. XML: dist/SKSE/Plugins/AnimationInjector/HMPCombat/HMPCombat.xml
- 플러그인이 HMP_Riposte_<무기>, HMP_Victim, HMP_VictimLethal, HMP_Break 이벤트를 보냄
- HKX: dist/meshes/actors/character/Animations/HMPCombat/ (1인 모션, 99 트랙, SE 64비트). HitFrame 주석은 HMPFrame 으로 바꿔 이중 타격 방지
- 타이밍(30fps): 타격 15f/64f, 처치 예정 NPC 는 81f 에 RiposteDeath(70f)로 전환
- 새 무기: Combat.cpp 의 kMotions/MotionFor 와 XML 에 같은 이름 추가

## 게임 확인 필요 (아직 결과 없음)
- AI 가 플러그인이 보낸 이벤트로 동작을 시작하는지, 1.7.104 지원 여부
- 1인 모션의 이동(root motion) 적용과 두 캐릭터 간 거리/방향
- 모드 무기 키워드 이름

## 파일
| 파일 | 역할 |
|---|---|
| src/Combat.cpp | 뒤잡/앞잡, 패링, 그로기, 훅 |
| src/Effects.cpp / Sound.cpp | 연출, WAV |
| src/Rewards.cpp / Guard.cpp / Diag.cpp | 회복·소모·반사 / 피해 보호 / KillImpl 훅 |
| src/Settings.* / Menu.cpp | INI, 메뉴 |

## 이전 작업에서 로그로 확인된 사실
- RestoreActorValue 2인자 선언은 적용 안 됨 -> vtable 06 직접 호출
- AttackBlockHandler vtable 훅은 호출 안 됨 -> PlayerControls 훅
- HitData.totalDamage 는 실제 타격보다 크게 나올 수 있음
- freeflow combat 과 함께 쓰면 일반 공격이 최대 체력의 15% 가 됨

## 사용자 요구
- 뒤잡 x5, 앞잡 x3, 알림 문구 없음, 회복 이펙트 없음, 메뉴는 기능별
- 말한 것 외에는 바꾸지 말 것, 수정본은 전체 소스 zip 으로
- 완성 후 최적화 예정
