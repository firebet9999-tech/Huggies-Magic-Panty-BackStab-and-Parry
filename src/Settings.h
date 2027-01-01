#pragma once
#include <atomic>
#include <string>

// 메뉴(렌더 스레드)와 게임 스레드가 함께 읽으므로 atomic
// 설정 추가 방법: 여기 항목 선언 -> ForEachFloat/ForEachBool 목록에 추가 -> INI 에 추가 -> 필요하면 Menu.cpp 의 Page() 분류.
// INI 키 첫 글자: f 실수, i 정수(메뉴에서 정수 표시), b 참/거짓.
struct Settings {
	struct Float { const char* section; const char* key; const char* label; float def, min, max; std::atomic<float> value{}; };
	struct Bool { const char* section; const char* key; const char* label; bool def; std::atomic<bool> value{};
		explicit operator bool() const { return value.load(); } };

	Float backstabMult{ "Damage", "fBackstabMult", "뒤잡 데미지 배율", 5.f, 1.f, 20.f };
	Float riposteMult{ "Damage", "fRiposteMult", "앞잡 데미지 배율", 3.f, 1.f, 20.f };

	Float range{ "Critical", "fRange", "발동 거리", 140.f, 80.f, 200.f };
	Float behindCone{ "Critical", "fBehindCone", "등 뒤 판정 각도", 100.f, 30.f, 180.f };
	Float riposteRange{ "Critical", "fRiposteRange", "앞잡 발동 거리", 230.f, 100.f, 400.f };
	Float getUpCut{ "Critical", "fGetUpCutAfter", "일어나는 모션 재생 시간(초, 0=끝까지)", 3.8f, 0.f, 6.f };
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
	Float launchForce{ "Paired", "fLaunchForce", "앞잡: 날리는 힘", 2.5f, 0.3f, 30.f };

	Float parryHeal{ "Reward", "fParryHeal", "패링 성공 체력 회복(수치)", 10.f, 0.f, 200.f };
	Float parryHealPct{ "Reward", "fParryHealPercent", "패링 성공 체력 회복(최대치 %)", 5.f, 0.f, 100.f };
	Float critHeal{ "Reward", "fCriticalHeal", "뒤잡/앞잡 체력 회복(수치)", 20.f, 0.f, 300.f };
	Float critHealPct{ "Reward", "fCriticalHealPercent", "뒤잡/앞잡 체력 회복(최대치 %)", 8.f, 0.f, 100.f };
	Float hitStamina{ "Reward", "fLightHitStamina", "약공격 적중 스태미나 회복", 8.f, 0.f, 100.f };
	Float missLight{ "Reward", "fMissLightStamina", "약공격 빗나감 스태미나 소모", 5.f, 0.f, 100.f };
	Float missPower{ "Reward", "fMissPowerStamina", "강공격 빗나감 스태미나 소모", 20.f, 0.f, 150.f };
	Float reflectMagicka{ "Reward", "fReflectMagicka", "투사체 반사 마나 소모", 20.f, 0.f, 200.f };
	Float reflectStamina{ "Reward", "fReflectStamina", "투사체 반사 스태미나 소모", 20.f, 0.f, 200.f };
	Bool missDrain{ "Reward", "bMissDrain", "빗나감 스태미나 소모 사용", true };
	Bool reflect{ "Reward", "bShieldReflect", "방패 투사체 반사 사용", true };
	Float maxNormalHit{ "Damage", "fMaxNormalHit", "일반 공격 1회 최대 피해(초과 시 되돌림)", 1500.f, 100.f, 100000.f };
	Float playerRecovery{ "Critical", "fPlayerRecovery", "마무리 후 플레이어 여운(초)", 0.f, 0.f, 3.f };
	Float blockStamina{ "Reward", "fBlockStamina", "방어 성공 시 방어자 스태미나 소모", 15.f, 0.f, 100.f };
	Float hitStopScale{ "Effects", "fHitStopScale", "히트스톱 중 플레이어 공격 속도(1에 가까울수록 약함)", 0.05f, 0.02f, 1.f };
	Float motionPercent{ "Paired", "fMotionPercent", "킬무브 재생 후 종료 지점(%)", 90.f, 40.f, 100.f };
	Float slamBack{ "Paired", "fSlamBack", "날리기: 미는 지점의 뒤쪽 거리(클수록 수평)", 100.f, 0.f, 300.f };
	Float groggyAnimDelay{ "Parry", "fGroggyAnimDelay", "패링 후 비틀거림 시작 지연(초)", 0.f, 0.f, 2.f };
	Float launchHeight{ "Paired", "fLaunchHeight", "날리기: 미는 지점의 높이(클수록 아래로)", 60.f, 0.f, 200.f };
	Float stuckSeconds{ "General", "fStuckResetSeconds", "공격 못 하는 NPC 풀기: 대기(초, 0=끔)", 6.f, 0.f, 30.f };
	Float criticalVolume{ "Effects", "fCriticalVolume", "뒤잡/앞잡 타격음 크기", 1.f, 0.f, 1.f };
	Float backstabForce{ "Paired", "fBackstabForce", "뒤잡: 날리는 힘", 2.f, 0.3f, 10.f };
	Float getUpDelay{ "Critical", "fGetUpDelay", "일어나기 요청 시점(초)", 1.2f, 0.1f, 10.f };

	Float parryWindow{ "Parry", "fParryWindow", "패링 인정 시간(초)", 0.3f, 0.05f, 1.f };
	Float parryCooldown{ "Parry", "fWhiffCooldown", "패링 실패 후 대기(초)", 0.5f, 0.f, 3.f };
	Float groggyStyle{ "Parry", "iGroggyStyle", "그로기 자세 (0 서서 비틀, 1 무릎 꿇기: 앞잡 지연)", 0.f, 0.f, 1.f };
	Float groggy{ "Parry", "fGroggySeconds", "그로기 시간(초)", 3.f, 1.f, 10.f };

	Bool applyDifficulty{ "Damage", "bApplyDifficulty", "난이도 배율 적용", true };
	Bool applyArmor{ "Damage", "bApplyArmor", "방어도 적용", true };
	Bool victimInvulnerable{ "General", "bVictimInvulnerable", "뒤잡/앞잡 모션 중 NPC 무적", false };
	Bool damageAtEnd{ "Damage", "bDamageAtMotionEnd", "모션이 끝날 때 데미지 적용", true };
	Bool killDiag{ "General", "bKillDiagnostics", "즉사 원인 기록(진단)", false };
	Bool damageGuard{ "Damage", "bDamageGuard", "비정상 피해 보호", false };
	Bool hookInput{ "Diagnostics", "bHookInput", "[재시작] 입력 훅 (끄면 킬무브 발동 불가)", true };
	Bool hookUpdate{ "Diagnostics", "bHookUpdate", "[재시작] 프레임 훅 (끄면 모드 대부분 정지)", true };
	Bool hookKill{ "Diagnostics", "bHookKill", "[재시작] 사망 함수 훅 (끄면 즉사 차단 해제)", true };
	Bool parryEffect{ "General", "bParryEffect", "패링 성공 발광/효과음", true };
	Float parrySize{ "Effects", "fParrySparkSize", "패링 파티클 크기", 1.5f, 0.2f, 5.f };
	Float parryCount{ "Effects", "iParrySparkCount", "패링 파티클 개수", 4.f, 0.f, 20.f };
	Float parryVolume{ "Effects", "fParryVolume", "패링 효과음 크기", 1.f, 0.f, 1.f };
	Float killChancePlayer{ "Killmove", "iKillChancePlayer", "바닐라 킬무브 확률: 플레이어→NPC (-1 게임 기본)", -1.f, -1.f, 100.f };
	Float killChanceNPC{ "Killmove", "iKillChanceNPC", "바닐라 킬무브 확률: NPC→플레이어 (-1 게임 기본)", -1.f, -1.f, 100.f };
	Float blurIndex{ "Effects", "iBlurEffect", "라디얼 블러 종류 번호", 0.f, 0.f, 39.f };
	Float blurStrength{ "Effects", "fStabBlur", "뒤잡/앞잡 라디얼 블러 세기", 1.6f, 0.f, 2.f };
	Float blurSeconds{ "Effects", "fBlurSeconds", "라디얼 블러 지속(초)", 0.35f, 0.05f, 2.f };
	Float stabShake{ "Effects", "fStabShake", "뒤잡/앞잡 카메라 흔들림", 0.f, 0.f, 2.f };
	Float shakeSeconds{ "Effects", "fShakeSeconds", "흔들림/진동 지속(초)", 0.2f, 0.05f, 1.f };
	Bool hitEffects{ "General", "bHitEffects", "일반 타격감 효과 사용", true };
	bool testBlur = false;  // 메뉴의 미리보기 버튼

	// [무기][0 히트스톱(초), 1 카메라 흔들림, 2 컨트롤러 진동, 3 라디얼 블러]
	static constexpr int kWeapons = 7, kEffects = 4;
	Float weapon[kWeapons][kEffects];
	static const char* WeaponName(int i)
	{
		static const char* names[] = { "단검", "한손검", "도끼/둔기", "양손검", "양손도끼/해머", "맨손", "활" };
		return names[i];
	}
	Settings()
	{
		static const char* keys[] = { "Dagger", "Sword", "AxeMace", "Greatsword", "Battleaxe", "Unarmed", "Bow" };
		static const char* effects[] = { "HitStop", "Shake", "Rumble", "Blur" };
		static const char* labels[] = { "히트스톱(초)", "카메라 흔들림", "컨트롤러 진동", "라디얼 블러" };
		static const float stop[] = { 0.03f, 0.05f, 0.07f, 0.09f, 0.12f, 0.03f, 0.0f };
		static const float shake[] = { 0.15f, 0.25f, 0.35f, 0.45f, 0.6f, 0.15f, 0.1f };
		static std::string names[kWeapons][kEffects], texts[kWeapons][kEffects];
		for (int w = 0; w < kWeapons; ++w) {
			for (int e = 0; e < kEffects; ++e) {
				names[w][e] = std::string("f") + keys[w] + effects[e];
				texts[w][e] = std::string(WeaponName(w)) + " " + labels[e];
				auto& v = weapon[w][e];
				v.section = "HitEffects";
				v.key = names[w][e].c_str();
				v.label = texts[w][e].c_str();
				v.def = e == 0 ? stop[w] : e == 1 ? shake[w] : e == 2 ? shake[w] * 0.8f : 0.0f;
				v.min = 0.0f;
				v.max = e == 0 ? 0.3f : 2.0f;
				v.value = v.def;
			}
		}
	}

	Bool backstabOn{ "General", "bBackstab", "뒤잡 사용", true };
	Bool parryOn{ "General", "bParry", "패링/앞잡 사용", true };
	Bool hostileOnly{ "General", "bHostileOnly", "적대 대상만 뒤잡", false };
	Bool invulnerable{ "General", "bInvulnerableDuringCritical", "뒤잡/앞잡 중 무적", true };
	Bool debug{ "General", "bDebugLog", "디버그 로그", false };

	template <class F> void ForEachFloat(F&& f)
	{
		for (auto* p : { &backstabMult, &riposteMult, &range, &behindCone, &frontCone, &dist1H, &distDagger, &dist2H,
				 &cooldown, &parryWindow, &parryCooldown, &groggy,
				 &motion, &stabTime, &stabTime2HM, &stabTime2HW, &idle1H, &idle2HM, &idle2HW, &launchForce, &getUpDelay, &backstabForce, &riposteRange, &ghostExtra, &getUpCut,
				 &parrySize, &parryCount, &parryVolume, &killChancePlayer, &killChanceNPC, &blurIndex, &blurStrength, &blurSeconds, &stabShake, &shakeSeconds,
				 &parryHeal, &parryHealPct, &critHeal, &critHealPct, &hitStamina, &missLight, &missPower, &reflectMagicka, &reflectStamina, &maxNormalHit, &groggyStyle, &playerRecovery, &blockStamina, &hitStopScale, &motionPercent, &slamBack, &groggyAnimDelay, &launchHeight, &stuckSeconds, &criticalVolume }) f(*p);
		for (auto& row : weapon)
			for (auto& v : row) f(v);
	}
	template <class F> void ForEachBool(F&& f)
	{
		for (auto* p : { &backstabOn, &parryOn, &hostileOnly, &invulnerable, &debug, &parryEffect, &hookInput, &hookUpdate, &hookKill, &damageGuard, &killDiag, &victimInvulnerable, &damageAtEnd, &applyDifficulty, &applyArmor, &hitEffects, &missDrain, &reflect }) f(*p);
	}

	static Settings& Get();
	void Reset();
	void Load();
	bool Save();
};
