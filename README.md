# HMP Combat (Skyrim SE 1.7.104)

## 빌드
- PC: `powershell -ExecutionPolicy Bypass -File build.ps1`
- 또는 이 폴더 전체를 GitHub 저장소에 올리면 Actions 가 빌드합니다(Artifacts 에서 다운로드).

## 설치 요구사항
SKSE 2.3.1, Address Library(1.7.104), SKSE Menu Framework(선택), VC++ 런타임.
ESP, Nemesis/Pandora 불필요. zxlice 원본 모드와 동시에 켜지 마세요.

## 조작
- 백스탭: 근접 무기를 뽑고 적 등 뒤 가까이에서 공격
- 패링: 적 공격이 닿기 직전에 방어
- 앞잡: 그로기(무릎 꿇음) 적 정면에서 공격

## 테스트 순서 (bDebugLog=true, 로그: Documents\My Games\Skyrim Special Edition\SKSE\HMPCombat.log)
1. 로그에 `runtime 1.7.104` 와 `ready` 확인
2. 백스탭 시 `critical: base=.. extra=..` 가 찍히는지 (체력 감소 = 일반의 5배인지)
3. 검/단검/양손 무기로 거리 확인, 빗나가면 fDistance* 조정
4. 패링 → 그로기 → 앞잡(3배)
5. 그로기 중 저장/불러오기, 벽·계단 근처에서 백스탭
6. 백스탭 일격으로 처치했을 때 처치 판정(경험치/퀘스트)

## 알려진 한계
- 전용 찌르기 모션이 아니라 바닐라 제자리 파워어택을 사용합니다.
- 플레이어 전용(팔로워 미지원), 인간형/언데드만 대상.
- 바닐라 은신 공격 배수가 있으면 그 결과에 다시 5배가 곱해집니다.
- MCO 등 공격 시스템을 바꾸는 모드와는 호환 확인이 필요합니다.
- 치명적인 일격은 패링으로 되돌리지 못할 수 있습니다.

## 라이선스
CommonLibSSE-NG 를 정적 링크하므로 GPL-3.0-or-later.

## 필수
Animation Injector 가 없으면 뒤잡/앞잡이 동작하지 않습니다. 자세한 내용은 DEVNOTES.md.
