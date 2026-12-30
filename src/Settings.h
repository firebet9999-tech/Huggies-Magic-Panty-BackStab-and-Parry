#pragma once
#include <atomic>

// 메뉴(렌더 스레드)와 게임 스레드가 함께 읽으므로 atomic
struct Settings {
	struct Float { const char* section; const char* key; const char* label; float def, min, max; std::atomic<float> value{}; };
	struct Bool { const char* section; const char* key; const char* label; bool def; std::atomic<bool> value{};
		explicit operator bool() const { return value.load(); } };

	Float backstabMult{ "Damage", "fBackstabMult", "Backstab damage x", 5.f, 1.f, 20.f };
	Float riposteMult{ "Damage", "fRiposteMult", "Riposte damage x", 3.f, 1.f, 20.f };

	Float range{ "Critical", "fRange", "Activation range", 140.f, 80.f, 200.f };
	Float behindCone{ "Critical", "fBehindCone", "Behind angle (deg)", 100.f, 30.f, 180.f };
	Float frontCone{ "Critical", "fFrontCone", "Riposte front angle (deg)", 120.f, 30.f, 180.f };
	Float dist1H{ "Critical", "fDistance1H", "Snap distance 1H", 80.f, 40.f, 150.f };
	Float distDagger{ "Critical", "fDistanceDagger", "Snap distance dagger", 65.f, 40.f, 150.f };
	Float dist2H{ "Critical", "fDistance2H", "Snap distance 2H", 100.f, 40.f, 160.f };
	Float lockSeconds{ "Critical", "fLockSeconds", "Attack lock (sec)", 1.4f, 0.5f, 4.f };
	Float knockDelay{ "Critical", "fKnockdownDelay", "Knockdown delay after hit (sec)", 0.3f, 0.f, 1.5f };
	Float knockForce{ "Critical", "fKnockdownForce", "Knockdown force", 1.5f, 0.f, 10.f };
	Float cooldown{ "Critical", "fVictimCooldown", "Same target cooldown (sec)", 6.f, 0.f, 30.f };

	// 0=은신 후방 킬 모션, 1=BackStab 킬 모션, 2=강공격 (한손검/단검 + 인간 NPC)
	Float motion{ "Paired", "iBackstabMotion", "Motion 0:sneak 1:backstab 2:power", 0.f, 0.f, 2.f };
	Float stabTime{ "Paired", "fStabTime", "Hit time 1H (sec)", 1.2f, 0.1f, 5.f };
	Float stabTime2HM{ "Paired", "fStabTime2HM", "Hit time greatsword (sec)", 1.5f, 0.1f, 5.f };
	Float stabTime2HW{ "Paired", "fStabTime2HW", "Hit time battleaxe/hammer (sec)", 1.6f, 0.1f, 5.f };
	// 로그의 pool 번호. -1 = 무작위
	Float idle1H{ "Paired", "iIdle1H", "Killmove # 1H (-1 random)", -1.f, -1.f, 30.f };
	Float idle2HM{ "Paired", "iIdle2HM", "Killmove # greatsword (-1 random)", -1.f, -1.f, 30.f };
	Float idle2HW{ "Paired", "iIdle2HW", "Killmove # axe/hammer (-1 random)", -1.f, -1.f, 30.f };
	Float launchDelay{ "Paired", "fLaunchDelay", "Launch delay after hit (sec)", 0.8f, 0.1f, 4.f };
	Float launchForce{ "Paired", "fLaunchForce", "Ragdoll launch force", 8.f, 0.f, 30.f };

	Float parryWindow{ "Parry", "fParryWindow", "Parry window (sec)", 0.3f, 0.05f, 1.f };
	Float parryCooldown{ "Parry", "fWhiffCooldown", "Failed parry cooldown (sec)", 0.5f, 0.f, 3.f };
	Float groggy{ "Parry", "fGroggySeconds", "Groggy duration (sec)", 3.f, 1.f, 10.f };

	Bool parryEffect{ "General", "bParryEffect", "Parry glow and sound", true };
	Bool backstabOn{ "General", "bBackstab", "Enable backstab", true };
	Bool parryOn{ "General", "bParry", "Enable parry / riposte", true };
	Bool hostileOnly{ "General", "bHostileOnly", "Backstab hostile targets only", false };
	Bool invulnerable{ "General", "bInvulnerableDuringCritical", "No damage during critical", true };
	Bool notify{ "General", "bNotify", "Show messages", true };
	Bool debug{ "General", "bDebugLog", "Debug log", false };

	template <class F> void ForEachFloat(F&& f)
	{
		for (auto* p : { &backstabMult, &riposteMult, &range, &behindCone, &frontCone, &dist1H, &distDagger, &dist2H,
				 &lockSeconds, &knockDelay, &knockForce, &cooldown, &parryWindow, &parryCooldown, &groggy,
				 &motion, &stabTime, &stabTime2HM, &stabTime2HW, &idle1H, &idle2HM, &idle2HW, &launchDelay, &launchForce }) f(*p);
	}
	template <class F> void ForEachBool(F&& f)
	{
		for (auto* p : { &backstabOn, &parryOn, &hostileOnly, &invulnerable, &notify, &debug, &parryEffect }) f(*p);
	}

	static Settings& Get();
	void Reset();
	void Load();
	bool Save();
};
