#pragma once
namespace fx {
	void Init();                      // 폼 검색 (kDataLoaded)
	void Update(RE::PlayerCharacter* pc);
	void Reset();                     // 시간 배율/전역값 원복
	void OnPlayerHit(RE::PlayerCharacter* pc, RE::Actor* victim);
	void Parry(RE::PlayerCharacter* pc, RE::Actor* attacker);
	void Begin(RE::PlayerCharacter* pc, bool blunt);
	void Stab(RE::PlayerCharacter* pc, RE::Actor* victim);
	void Withdraw();
}
