#pragma once
// 회복/소모/투사체 반사. 모든 함수는 게임 스레드에서 호출
namespace rewards {
	void Init();
	void Reset();
	void Update(RE::PlayerCharacter* pc, float dt, bool critical);
	void OnMeleeHit(RE::PlayerCharacter* pc, RE::Actor* victim, bool blocked);
	void OnParry(RE::PlayerCharacter* pc);
	void OnCritical(RE::PlayerCharacter* pc);
	void OnProjectile(RE::PlayerCharacter* pc, RE::Actor* shooter, RE::FormID source);
}
