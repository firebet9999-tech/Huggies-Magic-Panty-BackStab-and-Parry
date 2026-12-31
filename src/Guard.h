#pragma once
// 결과 보장용 안전장치: 킬무브의 직접 처치 차단 + 일반 타격의 비정상 피해 되돌리기
namespace guard {
	void Reset();
	void Update(RE::PlayerCharacter* pc, float dt);
	void OnMeleeHit(RE::Actor* victim, bool reference);  // reference: 막히지 않은 약공격
	float ReferenceDamage(RE::Actor* victim);  // 현재 무기의 직전 정상 타격 피해, 없으면 0
	void Allow(RE::Actor* victim);  // 뒤잡/앞잡의 큰 데미지는 검사 제외
	bool BlockKill(RE::Actor* victim, RE::Actor* attacker);
}
