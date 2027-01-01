// 연출: 패링 스파크/소리, 타격 사운드, 블러, 카메라, 히트스톱, 킬무브 확률.
#include "PCH.h"
#include "Effects.h"
#include "Settings.h"
#include "Sound.h"

// 모든 함수는 게임 스레드에서 호출된다
namespace fx {
namespace {
	using Clock = std::chrono::steady_clock;

	std::string g_spark;                              // 스파크 nif 경로
	std::vector<RE::TESImageSpaceModifier*> g_blurs;  // 라디얼 블러 트랙이 있는 IMAD
	RE::TESGlobal* g_killChance = nullptr;
	float g_killOriginal = -1;
	bool g_slowed = false;
	Clock::time_point g_slowEnd{}, g_lastHit{};
	RE::TESImageSpaceModifier* g_activeBlur = nullptr;
	Clock::time_point g_blurEnd{};
	RE::TESImageSpaceModifier* g_neutral = nullptr;  // 색조/페이드 키가 가장 적은 효과

	// 원본 트랙 보관. NiPointer 참조 수를 건드리지 않도록 바이트 그대로 옮긴다
	struct Tracks {
		std::uint8_t hdr[sizeof(RE::TESImageSpaceModifier::hdr)];
		std::uint8_t cinematic[sizeof(RE::TESImageSpaceModifier::cinematic)];
		std::uint8_t tint[sizeof(RE::TESImageSpaceModifier::tintColor)];
		std::uint8_t fade[sizeof(RE::TESImageSpaceModifier::fadeColor)];
		std::uint32_t tintKeys, fadeKeys;
	} g_saved{};
	RE::TESImageSpaceModifier* g_patched = nullptr;

	void Copy(Tracks& out, const RE::TESImageSpaceModifier* in)
	{
		std::memcpy(out.hdr, &in->hdr, sizeof(out.hdr));
		std::memcpy(out.cinematic, &in->cinematic, sizeof(out.cinematic));
		std::memcpy(out.tint, &in->tintColor, sizeof(out.tint));
		std::memcpy(out.fade, &in->fadeColor, sizeof(out.fade));
		out.tintKeys = in->data.tintColor;
		out.fadeKeys = in->data.fadeColor;
	}

	void Paste(RE::TESImageSpaceModifier* out, const Tracks& in)
	{
		std::memcpy(static_cast<void*>(&out->hdr), in.hdr, sizeof(in.hdr));
		std::memcpy(static_cast<void*>(&out->cinematic), in.cinematic, sizeof(in.cinematic));
		std::memcpy(static_cast<void*>(&out->tintColor), in.tint, sizeof(in.tint));
		std::memcpy(static_cast<void*>(&out->fadeColor), in.fade, sizeof(in.fade));
		out->data.tintColor = in.tintKeys;
		out->data.fadeColor = in.fadeKeys;
	}

	void RestoreBlur()
	{
		if (g_patched) Paste(g_patched, g_saved);
		g_patched = nullptr;
	}

	Settings& Cfg() { return Settings::Get(); }

	bool Alternate()  // 1번/2번 소리를 번갈아 사용
	{
		static bool first = false;
		return first = !first;
	}

	// 둔기(철퇴, 워해머)는 박는 소리, 나머지는 칼 소리
	bool Blunt(RE::PlayerCharacter* pc)
	{
		auto* obj = pc->GetEquippedObject(false);
		auto* w = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
		return w && (w->IsOneHandedMace() || w->HasKeywordString("WeapTypeWarhammer"));
	}

	Clock::duration Seconds(float s) { return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(s)); }

	std::string Lower(const char* s)
	{
		std::string out = s ? s : "";
		for (auto& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		return out;
	}

	float g_speedRight = 1.0f, g_speedLeft = 1.0f;

	void RestoreSpeed()
	{
		if (auto* pc = RE::PlayerCharacter::GetSingleton()) {
			pc->SetGraphVariableFloat("weaponSpeedMult", g_speedRight);
			pc->SetGraphVariableFloat("leftWeaponSpeedMult", g_speedLeft);
		}
	}

	void HitStop(float seconds)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (seconds <= 0 || !pc) return;
		if (!g_slowed) {
			if (!pc->GetGraphVariableFloat("weaponSpeedMult", g_speedRight)) g_speedRight = 1.0f;
			if (!pc->GetGraphVariableFloat("leftWeaponSpeedMult", g_speedLeft)) g_speedLeft = 1.0f;
		}
		g_slowed = true;
		g_slowEnd = Clock::now() + Seconds(seconds);
		const float scale = Cfg().hitStopScale.value;
		pc->SetGraphVariableFloat("weaponSpeedMult", scale);
		pc->SetGraphVariableFloat("leftWeaponSpeedMult", scale);
	}

	void CameraShake(const RE::NiPoint3& pos, float strength, float seconds)
	{
		if (strength <= 0 || seconds <= 0) return;
		using func_t = void (*)(float, const RE::NiPoint3&, float);
		static REL::Relocation<func_t> func{ RELOCATION_ID(32275, 33012) };
		func(strength, pos, seconds);
	}

	// 컨트롤러 진동: Papyrus Game.ShakeController
	void Rumble(float strength, float seconds)
	{
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm || strength <= 0) return;
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
		auto* args = RE::MakeFunctionArguments(static_cast<float>(strength), static_cast<float>(strength), static_cast<float>(seconds));
		vm->DispatchStaticCall("Game", "ShakeController", args, callback);
	}

	void Blur(RE::Actor* target, float strength)
	{
		if (strength <= 0 || g_blurs.empty()) return;
		int index = static_cast<int>(std::lround(Cfg().blurIndex.value.load()));
		index = std::clamp(index, 0, static_cast<int>(g_blurs.size()) - 1);
		auto* imod = g_blurs[index];
		auto* node = target ? target->Get3D() : nullptr;
		imod->data.useTargetForRadialBlur = node != nullptr;  // 적을 중심으로 흐려지게
		if (g_activeBlur) RE::ImageSpaceModifierInstanceForm::Stop(g_activeBlur);
		RestoreBlur();
		if (g_neutral && g_neutral != imod) {
			Copy(g_saved, imod);
			Tracks clean{};
			Copy(clean, g_neutral);
			Paste(imod, clean);
			g_patched = imod;
		}
		RE::ImageSpaceModifierInstanceForm::Trigger(imod, strength, node);
		g_activeBlur = imod;
		g_blurEnd = Clock::now() + Seconds(Cfg().blurSeconds.value);
	}

	// 0 단검, 1 한손검, 2 도끼/둔기, 3 양손검, 4 양손도끼/해머, 5 맨손, 6 활
	int WeaponClass(RE::PlayerCharacter* pc)
	{
		auto* obj = pc->GetEquippedObject(false);
		auto* w = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
		if (!w || w->IsHandToHandMelee()) return 5;
		if (w->IsBow() || w->IsCrossbow()) return 6;
		if (w->IsOneHandedDagger()) return 0;
		if (w->IsOneHandedSword()) return 1;
		if (w->IsTwoHandedSword()) return 3;
		if (w->IsTwoHandedAxe()) return 4;
		return 2;
	}
}

void Init()
{
	SKSE::log::info("[diag] sounds loaded: {}/{}", sound::Load(), static_cast<int>(sound::kCount));
	g_killChance = RE::TESForm::LookupByEditorID<RE::TESGlobal>("KillMoveRandom");
	g_blurs.clear();
	g_neutral = nullptr;
	g_spark.clear();
	const auto& [map, lock] = RE::TESForm::GetAllForms();
	RE::BSReadLockGuard guard{ lock };
	if (!map) return;
	for (auto& [id, form] : *map) {
		if (!form) continue;
		if (form->Is(RE::FormType::Impact)) {
			auto* impact = form->As<RE::BGSImpactData>();
			const char* model = impact ? impact->GetModel() : nullptr;
			const auto name = Lower(model);
			if (name.find("spark") != std::string::npos && (g_spark.empty() || name.find("metal") != std::string::npos)) g_spark = model;
		} else if (form->Is(RE::FormType::ImageAdapter)) {
			auto* imod = form->As<RE::TESImageSpaceModifier>();
			if (imod && (!g_neutral || imod->data.tintColor + imod->data.fadeColor < g_neutral->data.tintColor + g_neutral->data.fadeColor))
				g_neutral = imod;
			if (imod && imod->data.radialBlurStrength >= 2 && imod->data.duration > 0.05f && imod->data.duration <= 2.0f) g_blurs.push_back(imod);
		}
	}
	// 트랙 키가 많은 것부터 (실제 블러를 쓰는 효과일 가능성이 높음)
	std::ranges::sort(g_blurs, [](auto* a, auto* b) {
		return a->data.radialBlurStrength != b->data.radialBlurStrength ? a->data.radialBlurStrength > b->data.radialBlurStrength :
		                                                                  a->GetFormID() < b->GetFormID();
	});
	for (std::size_t n = 0; n < g_blurs.size() && n < 40; ++n)
		SKSE::log::info("blur #{} {:08X} keys={} duration={:.2f}", n, g_blurs[n]->GetFormID(), g_blurs[n]->data.radialBlurStrength,
			g_blurs[n]->data.duration);
	SKSE::log::info("spark model: '{}', killmove global: {}", g_spark, g_killChance != nullptr);
}

void Update(RE::PlayerCharacter* pc)
{
	sound::Update();
	const auto now = Clock::now();
	if (g_slowed && now >= g_slowEnd) {
		g_slowed = false;
		RestoreSpeed();
	}
	if (g_activeBlur && now >= g_blurEnd) {
		RE::ImageSpaceModifierInstanceForm::Stop(g_activeBlur);
		g_activeBlur = nullptr;
		RestoreBlur();
	}
	if (std::exchange(Settings::Get().testBlur, false)) Blur(nullptr, Cfg().blurStrength.value);

	// 바닐라 킬무브 확률: 엔진 전역값이 하나뿐이라, 누가 공격 중인지에 따라 바꿔 넣는다
	if (!g_killChance) return;
	const float player = Cfg().killChancePlayer.value, npc = Cfg().killChanceNPC.value;
	if (player < 0 && npc < 0) {
		if (g_killOriginal >= 0) {
			g_killChance->value = g_killOriginal;
			g_killOriginal = -1;
		}
		return;
	}
	if (g_killOriginal < 0) g_killOriginal = g_killChance->value;
	bool npcAttacking = false;
	if (!pc->IsAttacking()) {
		if (auto* lists = RE::ProcessLists::GetSingleton()) {
			for (auto& handle : lists->highActorHandles) {
				auto a = handle.get();
				if (a && a.get() != pc && a->IsAttacking() && a->IsHostileToActor(pc) && a->GetPosition().GetDistance(pc->GetPosition()) < 300.0f) {
					npcAttacking = true;
					break;
				}
			}
		}
	}
	const float chance = npcAttacking ? npc : player;
	g_killChance->value = chance < 0 ? g_killOriginal : chance;
}

void Reset()
{
	sound::StopAll();
	if (g_slowed) RestoreSpeed();
	g_slowed = false;
	if (g_activeBlur) RE::ImageSpaceModifierInstanceForm::Stop(g_activeBlur);
	g_activeBlur = nullptr;
	RestoreBlur();
	if (g_killChance && g_killOriginal >= 0) g_killChance->value = g_killOriginal;
	g_killOriginal = -1;
}

void OnPlayerHit(RE::PlayerCharacter* pc, RE::Actor* victim)
{
	if (!Cfg().hitEffects || !victim || victim->IsDead()) return;  // 시체를 때리면 물리가 튄다
	const auto now = Clock::now();
	if (now - g_lastHit < Seconds(0.15f)) return;  // 한 타격에 이벤트가 여러 번 온다
	g_lastHit = now;
	auto& w = Cfg().weapon[WeaponClass(pc)];
	const float seconds = Cfg().shakeSeconds.value;
	HitStop(w[0].value);
	CameraShake(pc->GetPosition(), w[1].value, seconds);
	Rumble(w[2].value, seconds);
	Blur(victim, w[3].value);
}

void Parry(RE::PlayerCharacter* pc, RE::Actor* attacker)
{
	if (!Cfg().parryEffect) return;
	sound::Play(Alternate() ? sound::kParry1 : sound::kParry2, Cfg().parryVolume.value);
	auto* cell = attacker->GetParentCell();
	if (!cell || g_spark.empty()) return;
	const auto a = attacker->GetPosition(), p = pc->GetPosition();
	const int count = static_cast<int>(std::lround(Cfg().parryCount.value.load()));
	for (int i = 0; i < count; ++i) {
		const float spread = 8.0f * static_cast<float>(i % 3 - 1);
		const RE::NiPoint3 pos{ (a.x + p.x) * 0.5f + spread, (a.y + p.y) * 0.5f - spread, p.z + 95.0f + 6.0f * static_cast<float>(i % 4) };
		const RE::NiPoint3 rot{ 0.0f, 0.0f, 0.8f * static_cast<float>(i) };
		RE::BSTempEffectParticle::Spawn(cell, 1.0f, g_spark.c_str(), rot, pos, Cfg().parrySize.value, 7, nullptr);
	}
}

void Stab(RE::PlayerCharacter* pc, RE::Actor* victim)
{
	sound::Play(Blunt(pc) ? (Alternate() ? sound::kBlunt1 : sound::kBlunt2) : sound::kStab, Cfg().criticalVolume.value);
	Blur(victim, Cfg().blurStrength.value);
	CameraShake(pc->GetPosition(), Cfg().stabShake.value, Cfg().shakeSeconds.value);
	Rumble(Cfg().stabShake.value, Cfg().shakeSeconds.value);
}

// 킬무브 끝에 칼을 뽑는 소리
void Withdraw(RE::PlayerCharacter* pc)
{
	if (!Blunt(pc)) sound::Play(sound::kDraw, Cfg().criticalVolume.value);
}
}
