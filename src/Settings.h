#pragma once
#include <atomic>

// 메뉴(렌더 스레드)와 게임 스레드가 함께 읽으므로 atomic
struct Settings {
	struct Float { const char* section; const char* key; const char* label; float def, min, max; std::atomic<float> value{}; };
	struct Bool { const char* section; const char* key; const char* label; bool def; std::atomic<bool> value{};
		explicit operator bool() const { return value.load(); } };

	Float backstabMult{ "Damage", "fBackstabMult", "백스탭 데미지 배율", 5.f, 1.f, 20.f };
	Float riposteMult{ "Damage", "fRiposteMult", "앞잡 데미지 배율", 3.f, 1.f, 20.f };

	Float range{ "Critical", "fRange", "발동 거리", 140.f, 80.f, 200.f };
	Float behindCone{ "Critical", "fBehindCone", "등 뒤 판정 각도", 100.f, 30.f, 180.f };
	Float riposteRange{ "Critical", "fRiposteRange", "앞잡 발동 거리", 230.f, 100.f, 400.f };
	Float getUpCut{ "Critical", "fGetUpCutAfter", "일어나기 시작 후 모션 끊기(초, 0=끔)", 1.3f, 0.f, 4.f };
	Float ghostExtra{ "Critical", "fInvulnerableExtra", "타격 종료 후 추가 무적(초)", 1.5f, 0.f, 4.f };
	Float frontCone{ "Critical", "fFrontCone", "앞잡 정면 판정 각도", 220.f, 30.f, 360.f };
	Float dist1H{ "Critical", "fDistance1H", "맞춤 거리: 한손", 80.f, 40.f, 150.f };
	Float distDagger{ "Critical", "fDistanceDagger", "맞춤 거리: 단검", 65.f, 40.f, 150.f };
	Float dist2H{ "Critical", "fDistance2H", "맞춤 거리: 양손", 100.f, 40.f, 160.f };
	Float cooldown{ "Critical", "fVictimCooldown", "같은 대상 재발동 대기(초)", 6.f, 0.f, 30.f };

	// 0=은신 후방 킬 모션, 1=BackStab 킬 모션, (한손검/단검 + 인간 NPC)
	Float motion{ "Paired", "iBackstabMotion", "모션 (0 은신 후방, 1 허리 찌르기)", 1.f, 0.f, 1.f };
	Float stabTime{ "Paired", "fStabTime", "타격 시점: 한손(초)", 1.2f, 0.1f, 5.f };
	Float stabTime2HM{ "Paired", "fStabTime2HM", "타격 시점: 양손검(초)", 1.5f, 0.1f, 5.f };
	Float stabTime2HW{ "Paired", "fStabTime2HW", "타격 시점: 도끼/해머(초)", 1.6f, 0.1f, 5.f };
	// 로그의 pool 번호. -1 = 무작위
	Float idle1H{ "Paired", "iIdle1H", "한손 킬무브 번호 (-1 무작위)", -1.f, -1.f, 30.f };
	Float idle2HM{ "Paired", "iIdle2HM", "양손검 킬무브 번호 (-1 무작위)", -1.f, -1.f, 30.f };
	Float idle2HW{ "Paired", "iIdle2HW", "도끼/해머 킬무브 번호 (-1 무작위)", -1.f, -1.f, 30.f };
	Float launchDelay{ "Paired", "fLaunchDelay", "타격 후 날리기까지(초)", 0.8f, 0.f, 4.f };
	Float launchForce{ "Paired", "fLaunchForce", "앞잡: 날리는 힘", 8.f, 0.f, 30.f };

	Float backstabForce{ "Paired", "fBackstabForce", "백스탭: 쓰러뜨리는 힘", 0.f, 0.f, 3.f };
	Float getUpDelay{ "Critical", "fGetUpDelay", "NPC가 일어나기 시작하는 시간(초)", 0.4f, 0.1f, 10.f };

	Float parryWindow{ "Parry", "fParryWindow", "패링 인정 시간(초)", 0.3f, 0.05f, 1.f };
	Float parryCooldown{ "Parry", "fWhiffCooldown", "패링 실패 후 대기(초)", 0.5f, 0.f, 3.f };
	Float groggy{ "Parry", "fGroggySeconds", "그로기 시간(초)", 3.f, 1.f, 10.f };

	Bool applyDifficulty{ "Damage", "bApplyDifficulty", "난이도 배율 적용", true };
	Bool applyArmor{ "Damage", "bApplyArmor", "방어도 적용", true };
	Bool parryEffect{ "General", "bParryEffect", "패링 성공 발광/효과음", true };
	Bool backstabOn{ "General", "bBackstab", "백스탭 사용", true };
	Bool parryOn{ "General", "bParry", "패링/앞잡 사용", true };
	Bool hostileOnly{ "General", "bHostileOnly", "적대 대상만 백스탭", false };
	Bool invulnerable{ "General", "bInvulnerableDuringCritical", "백스탭/앞잡 중 무적", true };
	Bool notify{ "General", "bNotify", "알림 문구 표시", true };
	Bool debug{ "General", "bDebugLog", "디버그 로그", false };

	template <class F> void ForEachFloat(F&& f)
	{
		for (auto* p : { &backstabMult, &riposteMult, &range, &behindCone, &frontCone, &dist1H, &distDagger, &dist2H,
				 &cooldown, &parryWindow, &parryCooldown, &groggy,
				 &motion, &stabTime, &stabTime2HM, &stabTime2HW, &idle1H, &idle2HM, &idle2HW, &launchDelay, &launchForce, &getUpDelay, &backstabForce, &riposteRange, &ghostExtra, &getUpCut }) f(*p);
	}
	template <class F> void ForEachBool(F&& f)
	{
		for (auto* p : { &backstabOn, &parryOn, &hostileOnly, &invulnerable, &notify, &debug, &parryEffect, &applyDifficulty, &applyArmor }) f(*p);
	}

	static Settings& Get();
	void Reset();
	void Load();
	bool Save();
};
