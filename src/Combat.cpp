// HMP Combat 핵심: 뒤잡/앞잡, 패링, 그로기. 작업 전 DEVNOTES.md 를 먼저 읽을 것.
// 모션은 Animation Injector(AI)가 재생한다. 이 플러그인은 애니메이션 이벤트(HMP_*)를 보내고
// 시간에 맞춰 데미지/소리/처치를 처리한다. 이벤트와 HKX 연결은 AnimationInjector/HMPCombat.xml.
// 흐름: ControlsHook -> TryCritical -> Update(15f 타격, 64f 타격, 처치) / 패링 -> HMP_Break
#include "PCH.h"
#include "Combat.h"
#include "Core.h"
#include "Diag.h"
#include "Guard.h"
#include "Effects.h"
#include "Rewards.h"
#include "Settings.h"

namespace combat {
namespace {
	enum class Kind { kBackstab, kRiposte };

	// 30fps 기준. XML 의 값(VictimLethal Exit at="2.7")과 함께 바꿀 것
	constexpr float kFirstHit = 15.0f / 30.0f;
	constexpr float kSecondHit = 64.0f / 30.0f;
	constexpr float kVictimLength = 168.0f / 30.0f;
	constexpr float kCutToDeath = 81.0f / 30.0f;
	constexpr float kDeathLength = 70.0f / 30.0f;
	constexpr float kKillAt = kCutToDeath + kDeathLength - 0.07f;  // 일어서기 전에 래그돌로 넘김
	constexpr float kStanceLength = 106.0f / 30.0f;

	// 무기 폴더 = 이벤트 HMP_Riposte_<name>. length 는 Riposte.hkx 길이(초)
	struct Motion { const char* name; float length; bool blunt; };
	constexpr Motion kMotions[] = {
		{ "battleaxe", 4.5f, false }, { "claw", 4.133f, false }, { "colossalsword", 4.5f, false }, { "colossalweapon", 4.5f, true },
		{ "curvedgreatsword", 4.5f, false }, { "curvedsword", 3.933f, false }, { "dagger", 3.933f, false }, { "fist", 4.133f, false },
		{ "flail", 4.433f, true }, { "greatspear", 3.933f, false }, { "greatsword", 3.933f, false }, { "halberd", 3.933f, false },
		{ "heavythrusting", 3.933f, false }, { "katana", 3.933f, false }, { "mace", 4.433f, true }, { "reaper", 4.667f, false },
		{ "spear", 3.933f, false }, { "sword", 3.933f, false }, { "thrustingsword", 3.933f, false }, { "twinblade", 3.933f, false },
		{ "waraxe", 4.433f, false }, { "warhammer", 4.5f, true }
	};

	struct Critical {
		Kind kind;
		RE::ActorHandle victim;
		const Motion* motion;
		float total;
		bool lethal;
		RE::NiPoint3 spot;   // 두 모션이 맞물리는 NPC 의 자리
		float heading = 0;
		float time = 0;
		int hits = 0;
	};
	struct Timed { RE::ActorHandle actor; float left; };
	struct Affected { RE::ActorHandle actor; float idle = 0, age = 0, redraw = 0; int fixes = 0; };

	std::recursive_mutex g_lock;
	std::vector<Critical> g_crits;
	std::vector<Timed> g_groggy;    // StanceBreak 모션 중인 NPC
	std::vector<Timed> g_cooldown;
	std::vector<Timed> g_blockHits;
	std::vector<Affected> g_affected;
	float g_blockTime = 0, g_whiff = 0, g_bash = 0, g_busy = 0, g_lastHealth = 0, g_critHealth = 0;
	bool g_wasBlocking = false, g_windowOpen = false, g_attackPressed = false, g_injector = false;
	RE::ActorHandle g_parried;

	Settings& Cfg() { return Settings::Get(); }
	core::Vec2 XY(const RE::NiPoint3& p) { return { p.x, p.y }; }
	float Health(RE::Actor* a) { return a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth); }

	// ActorValueOwner vtable 06: (modifier, actorValue, value). 음수면 데미지.
	// 라이브러리 선언에 기대지 않고 직접 호출한다
	void ChangeValue(RE::Actor* a, RE::ActorValue av, float delta)
	{
		auto* owner = a->AsActorValueOwner();
		auto* vtbl = *reinterpret_cast<std::uintptr_t**>(owner);
		using Fn = void (*)(RE::ActorValueOwner*, std::uint32_t, RE::ActorValue, float);
		constexpr std::uint32_t kDamageModifier = 2;
		reinterpret_cast<Fn>(vtbl[0x06])(owner, kDamageModifier, av, delta);
	}

	void ChangeHealth(RE::Actor* a, float delta) { ChangeValue(a, RE::ActorValue::kHealth, delta); }

	void ClearKillMove(RE::Actor* a)
	{
		if (a) a->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kIsInKillMove);
	}

	bool g_ghost = false;
	// 백스탭/앞잡 중 플레이어 무적 (피격 자체를 무시)
	void SetPlayerGhost(bool on)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* base = pc ? pc->GetActorBase() : nullptr;
		if (!base || on == g_ghost) return;
		auto& flags = base->actorData.actorBaseFlags;
		using Flag = RE::ACTOR_BASE_DATA::Flag;
		if (on) {
			if (flags.any(Flag::kIsGhost, Flag::kInvulnerable)) return;  // 다른 모드/콘솔이 켠 상태는 건드리지 않음
			flags.set(Flag::kIsGhost, Flag::kInvulnerable);
		} else {
			flags.reset(Flag::kIsGhost, Flag::kInvulnerable);
		}
		g_ghost = on;
	}

	bool Usable(RE::Actor* a)
	{
		return a && !a->IsDead() && a->Is3DLoaded() && !a->IsOnMount() && !a->IsBleedingOut() &&
		       !a->AsActorState()->IsSwimming() &&
		       a->AsActorState()->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal;
	}

	RE::TESObjectWEAP* MeleeWeapon(RE::Actor* a)
	{
		auto* obj = a->GetEquippedObject(false);
		auto* w = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
		if (!w || w->IsBow() || w->IsCrossbow() || w->IsStaff()) return nullptr;
		return w;
	}

	void Place(RE::Actor* a, const RE::NiPoint3& pos, float heading)
	{
		a->data.angle.z = heading;
		a->SetPosition(pos, true);
	}

	const Motion* Find(std::string_view name)
	{
		for (const auto& m : kMotions)
			if (name == m.name) return &m;
		return nullptr;
	}

	// 장착 무기에 맞는 모션. 모드 무기는 키워드 이름으로 먼저 가른다. 근접이 아니면 nullptr
	const Motion* MotionFor(RE::PlayerCharacter* pc)
	{
		auto* obj = pc->GetEquippedObject(false);
		if (!obj) return Find("fist");
		auto* w = obj->As<RE::TESObjectWEAP>();
		if (!w || w->IsBow() || w->IsCrossbow() || w->IsStaff()) return nullptr;
		static constexpr std::pair<const char*, const char*> keywords[] = {
			{ "WeapTypeKatana", "katana" }, { "WeapTypeCurvedGreatsword", "curvedgreatsword" }, { "WeapTypeCurvedSword", "curvedsword" },
			{ "WeapTypeRapier", "thrustingsword" }, { "WeapTypeThrustingSword", "thrustingsword" }, { "WeapTypeEstoc", "heavythrusting" },
			{ "WeapTypeHeavyThrusting", "heavythrusting" }, { "WeapTypeColossalSword", "colossalsword" },
			{ "WeapTypeColossalWeapon", "colossalweapon" }, { "WeapTypeGreatSpear", "greatspear" }, { "WeapTypePike", "greatspear" },
			{ "WeapTypeSpear", "spear" }, { "WeapTypeHalberd", "halberd" }, { "WeapTypeQtrStaff", "twinblade" },
			{ "WeapTypeTwinblade", "twinblade" }, { "WeapTypeScythe", "reaper" }, { "WeapTypeReaper", "reaper" },
			{ "WeapTypeFlail", "flail" }, { "WeapTypeWhip", "flail" }, { "WeapTypeClaw", "claw" }, { "WeapTypeCestus", "fist" }
		};
		for (const auto& [keyword, folder] : keywords)
			if (w->HasKeywordString(keyword)) return Find(folder);
		if (w->IsHandToHandMelee()) return Find("fist");
		if (w->IsOneHandedDagger()) return Find("dagger");
		if (w->IsOneHandedSword()) return Find("sword");
		if (w->IsOneHandedAxe()) return Find("waraxe");
		if (w->IsOneHandedMace()) return Find("mace");
		if (w->IsTwoHandedSword()) return Find("greatsword");
		if (w->IsTwoHandedAxe()) return Find(w->HasKeywordString("WeapTypeWarhammer") ? "warhammer" : "battleaxe");
		return nullptr;
	}

	bool InCritical(const RE::ActorHandle& h)
	{
		return std::ranges::any_of(g_crits, [&](const Critical& c) { return c.victim == h; });
	}

	bool Groggy(const RE::ActorHandle& h)
	{
		return std::ranges::any_of(g_groggy, [&](const Timed& t) { return t.actor == h; });
	}

	void Watch(const RE::ActorHandle& actor)
	{
		for (auto& a : g_affected)
			if (a.actor == actor) {
				a.idle = a.age = 0;
				a.fixes = 0;
				return;
			}
		g_affected.push_back({ actor });
	}

	// 일반 공격의 최종 연산값 x 배율. 직전 정상 타격 기록이 있으면 그것을, 없으면 무기 공격력 x 방어도 x 난이도
	float CriticalDamage(RE::PlayerCharacter* pc, RE::Actor* victim, Kind kind)
	{
		RE::HitData hit{};
		hit.Populate(pc, victim, pc->GetEquippedEntryData(false));
		float diff = 1.0f;
		if (Cfg().applyDifficulty)
		if (auto* prefs = RE::INIPrefSettingCollection::GetSingleton()) {
			if (auto* s = prefs->GetSetting("iDifficulty:GamePlay")) {
				const char* names[] = { "fDiffMultHPByPCVE", "fDiffMultHPByPCE", "fDiffMultHPByPCN", "fDiffMultHPByPCH", "fDiffMultHPByPCVH", "fDiffMultHPByPCL" };
				const int d = std::clamp(static_cast<int>(s->data.i), 0, 5);
				if (auto* gs = RE::GameSettingCollection::GetSingleton())
					if (auto* m = gs->GetSetting(names[d])) diff = m->data.f;
			}
		}
		float base = std::fabs(hit.totalDamage);
		float armor = 0.0f;
		// HitData 가 이미 방어도를 뺐으면 다시 적용하지 않는다
		if (Cfg().applyArmor && hit.resistedPhysicalDamage <= 0.0f) {
			const float rating = std::max(0.0f, victim->AsActorValueOwner()->GetActorValue(RE::ActorValue::kDamageResist));
			armor = std::min(rating * 0.12f, 80.0f) / 100.0f;
			base *= 1.0f - armor;
		}
		SKSE::log::info("[diag] hitdata: total={:.1f} physical={:.1f} resisted={:.1f} armorApplied={:.2f}", hit.totalDamage,
			hit.physicalDamage, hit.resistedPhysicalDamage, armor);
		const float mult = kind == Kind::kBackstab ? Cfg().backstabMult.value.load() : Cfg().riposteMult.value.load();
		// 직전 일반 공격의 실제 피해 x 배율. 기록이 없으면 무기 공격력 기준
		const float reference = guard::ReferenceDamage(victim);
		// 게임의 HitData 값은 실제 타격보다 크게 나와 쓰지 않는다. 무기 공격력 기준
		float base2 = base;
		if (auto* obj = pc->GetEquippedObject(false))
			if (auto* weapon = obj->As<RE::TESObjectWEAP>())
				base2 = static_cast<float>(weapon->GetAttackDamage()) * (1.0f - armor);
		const float total = reference > 0 ? reference * mult : base2 * diff * mult;
		SKSE::log::info("[diag] critical reference={:.1f} base={:.1f} total={:.1f} health={:.1f}", reference, base2, total, Health(victim));
		return total;
	}

	// ESP 없이 바닐라 영혼 포획(보라색) 셰이더를 빌려 쓴다
	RE::TESEffectShader* ParryShader()
	{
		for (RE::FormID id : { 0x0004DBA4u, 0x0005AD5Cu }) {  // Soul Trap, Oakflesh
			auto* spell = RE::TESForm::LookupByID<RE::SpellItem>(id);
			if (!spell || spell->effects.empty()) continue;
			auto* effect = spell->effects[0] ? spell->effects[0]->baseEffect : nullptr;
			if (!effect) continue;
			if (effect->data.effectShader) return effect->data.effectShader;
			if (effect->data.enchantShader) return effect->data.enchantShader;
		}
		return nullptr;
	}

	void ShowGroggy(RE::Actor* a, float seconds)
	{
		if (!Cfg().parryEffect) return;
		if (auto* shader = ParryShader())
			a->ApplyEffectShader(shader, seconds);
		else
			SKSE::log::warn("parry shader not found");
	}

	// [핵심] 대상 선택 + 모션 시작. true 를 반환하면 게임의 공격 입력을 먹는다.
	bool TryCritical(RE::PlayerCharacter* pc)
	{
		if (g_busy > 0) return true;
		auto* lists = RE::ProcessLists::GetSingleton();
		const auto* motion = MotionFor(pc);
		if (!g_injector || !motion || !lists || !Usable(pc) || !pc->AsActorState()->IsWeaponDrawn() ||
			(pc->IsBlocking() && g_groggy.empty()))
			return false;

		const auto pcPos = pc->GetPosition();
		float best = 100000.0f;
		RE::NiPointer<RE::Actor> target;
		Kind kind{};
		for (auto& handle : lists->highActorHandles) {
			auto actor = handle.get();
			if (!actor || actor.get() == pc || !Usable(actor.get()) || !actor->HasKeywordString("ActorTypeNPC") || InCritical(handle)) continue;
			const bool groggy = Cfg().parryOn && Groggy(handle);
			if (!groggy && pc->IsBlocking()) continue;
			const auto pos = actor->GetPosition();
			const float d = core::Distance(XY(pcPos), XY(pos));
			const float limit = groggy ? Cfg().riposteRange.value.load() : Cfg().range.value.load();
			const float score = groggy ? d : d + 10000.0f;
			if (d >= limit || score >= best || std::fabs(pos.z - pcPos.z) > (groggy ? 96.0f : 48.0f)) continue;
			if (!core::InCone(XY(pcPos), pc->data.angle.z, XY(pos), groggy ? 200.0f : 120.0f, false)) continue;

			const bool cooling = std::ranges::any_of(g_cooldown, [&](const Timed& t) { return t.actor == handle; });
			Kind k;
			if (groggy && core::InCone(XY(pos), actor->data.angle.z, XY(pcPos), Cfg().frontCone.value, false))
				k = Kind::kRiposte;
			else if (!groggy && !cooling && Cfg().backstabOn && core::InCone(XY(pos), actor->data.angle.z, XY(pcPos), Cfg().behindCone.value, true) &&
					 (!Cfg().hostileOnly || actor->IsHostileToActor(pc)))
				k = Kind::kBackstab;
			else
				continue;

			bool unused = false;
			if (!pc->HasLineOfSight(actor.get(), unused)) continue;
			best = score;
			target = actor;
			kind = k;
		}
		if (!target) return false;

		const float total = CriticalDamage(pc, target.get(), kind);
		const bool lethal = !target->IsEssential() && total >= Health(target.get());

		// 위치 맞춤: 플레이어(카메라)는 그대로 두고 NPC 를 정면에 세운다. 뒤잡은 등을 보이게
		const float facing = pc->data.angle.z;
		const auto front = core::Forward(facing);
		const float distance = Cfg().victimDistance.value;
		const bool faceToFace = kind == Kind::kRiposte && Cfg().riposteFaces;
		const RE::NiPoint3 spot{ pcPos.x + front.x * distance, pcPos.y + front.y * distance, target->GetPosition().z };
		const float victimHeading = faceToFace ? facing + core::kPi : facing;
		Place(target.get(), spot, victimHeading);

		pc->NotifyAnimationGraph("attackStop");
		pc->NotifyAnimationGraph("blockStop");
		target->NotifyAnimationGraph("attackStop");
		const std::string event = std::string("HMP_Riposte_") + motion->name;
		pc->NotifyAnimationGraph(event.c_str());
		target->NotifyAnimationGraph(lethal ? "HMP_VictimLethal" : "HMP_Victim");

		const auto handle = target->GetHandle();
		std::erase_if(g_groggy, [&](const Timed& t) { return t.actor == handle; });
		g_crits.push_back({ kind, handle, motion, total, lethal, spot, victimHeading });
		g_busy = motion->length;
		g_critHealth = Health(pc);
		if (Cfg().invulnerable) SetPlayerGhost(true);
		Watch(handle);
		rewards::OnCritical(pc);
		fx::Begin(pc, motion->blunt);
		SKSE::log::info("[diag] critical {} {} total={:.1f} health={:.1f} lethal={}", motion->name,
			kind == Kind::kRiposte ? "riposte" : "backstab", total, Health(target.get()), lethal);
		return true;
	}

	// 치명타 한 번 = 절반씩 두 번. 처치 예정이면 죽는 모션이 끝날 때까지 체력 1 을 남긴다
	void Hit(RE::PlayerCharacter* pc, Critical& c, RE::Actor* victim)
	{
		float amount = c.total * 0.5f;
		if (c.lethal) amount = std::min(amount, std::max(0.0f, Health(victim) - 1.0f));
		guard::Allow(victim);
		ChangeHealth(victim, -amount);
		fx::Stab(pc, victim);
		SKSE::log::info("[diag] hit {}: -{:.1f} -> {:.1f}", c.hits, amount, Health(victim));
	}

	// false 를 반환하면 목록에서 제거
	bool UpdateCritical(RE::PlayerCharacter* pc, Critical& c, float dt)
	{
		c.time += dt;
		auto v = c.victim.get();
		if (!v || v->IsDead() || !v->Is3DLoaded()) return false;
		// 두 모션은 따로 만든 1인 모션이라, 밀려나기(64f) 전까지 자리와 방향을 고정해야 맞물린다
		if (c.time < kSecondHit) {
			if (core::Distance(XY(v->GetPosition()), XY(c.spot)) > 3.0f)
				Place(v.get(), c.spot, c.heading);
			else
				v->data.angle.z = c.heading;
		}
		if (c.hits == 0 && c.time >= kFirstHit) {
			Hit(pc, c, v.get());
			c.hits = 1;
		}
		if (c.hits == 1 && c.time >= kSecondHit) {
			Hit(pc, c, v.get());
			fx::Withdraw();
			c.hits = 2;
		}
		if (c.lethal) {
			if (c.time < kKillAt) return true;
			ChangeHealth(v.get(), -(Health(v.get()) + 10.0f));
			v->KillImpl(pc, c.total, true, true);  // 체력이 0 이하라 보호 훅을 통과한다
			SKSE::log::info("[diag] death: dead={}", v->IsDead());
			return false;
		}
		if (c.time < kVictimLength) return true;
		v->EvaluatePackage(false, false);
		g_cooldown.push_back({ c.victim, Cfg().cooldown.value });
		return false;
	}

	// 이 모드가 건드린 NPC 가 전투 중 공격을 못 하면 킬무브 표시/무기 상태를 초기화.
	void UpdateStuck(RE::PlayerCharacter* pc, float dt)
	{
		const float limit = Cfg().stuckSeconds.value;
		std::erase_if(g_affected, [&](Affected& s) {
			auto a = s.actor.get();
			s.age += dt;
			if (!a || a->IsDead() || !a->Is3DLoaded() || s.age > 90.0f) return true;
			if (s.redraw > 0) {  // 무기를 다시 뽑는 중
				s.redraw -= dt;
				if (s.redraw <= 0) {
					a->DrawWeaponMagicHands(true);
					a->EvaluatePackage(false, true);
				}
				return false;
			}
			const bool busy = limit <= 0 || !a->IsInCombat() || !a->IsHostileToActor(pc) || a->IsAttacking() ||
			                  a->AsActorState()->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
			                  a->GetPosition().GetDistance(pc->GetPosition()) > 250.0f || InCritical(s.actor) ||
			                  Groggy(s.actor);
			s.idle = busy ? 0.0f : s.idle + dt;
			if (s.idle < limit || s.fixes >= 3) return false;
			s.idle = 0;
			++s.fixes;
			auto& flags = a->GetActorRuntimeData().boolFlags;
			SKSE::log::info("[diag] stuck NPC reset: killMove={} attackDisabled={} drawn={}", a->IsInKillMove(),
				flags.all(RE::Actor::BOOL_FLAGS::kAttackingDisabled), a->AsActorState()->IsWeaponDrawn());
			ClearKillMove(a.get());
			flags.reset(RE::Actor::BOOL_FLAGS::kAttackingDisabled);
			ClearKillMove(pc);
			if (a->AsActorState()->IsWeaponDrawn()) {
				a->DrawWeaponMagicHands(false);
				s.redraw = 0.8f;
			} else {
				a->DrawWeaponMagicHands(true);
				a->EvaluatePackage(false, true);
			}
			return false;
		});
	}

	void Update(RE::PlayerCharacter* pc, float dt)
	{
		if (dt <= 0) return;

		// 플레이어 모션 중에는 이동 입력을 막는다
		if (g_busy > 0) {
			g_busy -= dt;
			if (auto* controls = RE::PlayerControls::GetSingleton()) controls->data.moveInputVec = { 0.0f, 0.0f };
			if (g_busy <= 0) {
				SetPlayerGhost(false);
				ClearKillMove(pc);
			}
		}
		g_bash = std::max(0.0f, g_bash - dt);
		if (pc->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash) g_bash = 0.8f;

		// 패링 창: 방어를 시작한 순간부터
		const bool blocking = pc->IsBlocking();
		g_whiff = std::max(0.0f, g_whiff - dt);
		if (blocking && !g_wasBlocking) {
			g_windowOpen = g_whiff <= 0;
			g_blockTime = 0;
			SKSE::log::info("[diag] block start (window={})", g_windowOpen);
		} else if (!blocking && g_wasBlocking && g_windowOpen) {
			g_whiff = Cfg().parryCooldown.value;
			g_windowOpen = false;
		}
		if (blocking) g_blockTime += dt;
		g_wasBlocking = blocking;

		for (auto& t : g_cooldown) t.left -= dt;
		std::erase_if(g_cooldown, [](const Timed& t) { return t.left <= 0; });

		for (auto* list : { &g_groggy, &g_blockHits }) {
			for (auto& t : *list) t.left -= dt;
			std::erase_if(*list, [](const Timed& t) { return t.left <= 0; });
		}
		std::erase_if(g_crits, [&](Critical& c) { return !UpdateCritical(pc, c, dt); });
		UpdateStuck(pc, dt);
	}

	// 방어에 성공한 쪽의 스태미나를 깎고, NPC 는 바닥나면 비틀거린다
	void DrainBlockStamina(RE::PlayerCharacter* pc, RE::Actor* victim, RE::Actor* attacker)
	{
		const auto handle = victim->GetHandle();
		if (std::ranges::any_of(g_blockHits, [&](const Timed& b) { return b.actor == handle; })) return;
		g_blockHits.push_back({ handle, 0.3f });
		auto* process = attacker->GetActorRuntimeData().currentProcess;
		const bool power = process && process->high && process->high->attackData &&
		                   process->high->attackData->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
		ChangeValue(victim, RE::ActorValue::kStamina, -Cfg().blockStamina.value * (power ? 2.0f : 1.0f));
		if (victim != pc && victim->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina) <= 1.0f) {
			victim->NotifyAnimationGraph("attackStop");
			victim->SetGraphVariableFloat("staggerDirection", 0.0f);
			victim->SetGraphVariableFloat("staggerMagnitude", 1.0f);
			victim->NotifyAnimationGraph("staggerStart");
		}
	}

	// 피격 이벤트(TESHitEvent). 패링 판정, 방어 스태미나, 일반 타격 효과.
	void OnHit(RE::Actor* victim, RE::Actor* attacker, bool blocked)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || victim->IsDead()) return;  // 시체에는 어떤 효과도 주지 않음
		if (blocked && (victim == pc || victim->HasKeywordString("ActorTypeNPC")))
			DrainBlockStamina(pc, victim, attacker);
		if (victim == pc) {
			SKSE::log::info("[diag] player hit: blocked={} window={} blockTime={:.2f} melee={}", blocked, g_windowOpen, g_blockTime,
				MeleeWeapon(attacker) != nullptr);
			if (g_bash > 0 || !Cfg().parryOn || !blocked || !g_windowOpen || g_blockTime > Cfg().parryWindow.value || !MeleeWeapon(attacker)) return;
			g_windowOpen = false;  // 방어 1회당 패링 1회
			if (attacker->HasKeywordString("ActorTypeNPC") && Usable(attacker)) g_parried = attacker->GetHandle();
			fx::Parry(pc, attacker);
			return;
		}
		if (attacker == pc && g_busy <= 0) {
			rewards::OnMeleeHit(pc, victim, blocked);
			auto* process = pc->GetActorRuntimeData().currentProcess;
			const bool power = process && process->high && process->high->attackData &&
			                   process->high->attackData->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
			guard::OnMeleeHit(victim, !blocked && !power && !pc->IsSneaking());
			if (!blocked) fx::OnPlayerHit(pc, victim);
		}
	}

	// 패링 성공: NPC 는 StanceBreak(모션 길이 = 그로기 시간). 처리 중 플레이어 피해 되돌림
	void ApplyPending(RE::PlayerCharacter* pc)
	{
		float health = Health(pc);
		if (auto attacker = g_parried.get()) {
			if (!pc->IsDead() && g_lastHealth > health) ChangeHealth(pc, g_lastHealth - health);
			const auto h = g_parried;
			if (!InCritical(h)) {
				std::erase_if(g_groggy, [&](const Timed& t) { return t.actor == h; });
				g_groggy.push_back({ h, kStanceLength });
				attacker->NotifyAnimationGraph("attackStop");
				attacker->NotifyAnimationGraph("recoilStop");
				attacker->NotifyAnimationGraph("HMP_Break");
				ShowGroggy(attacker.get(), kStanceLength);
				Watch(h);
			}
			pc->NotifyAnimationGraph("recoilStop");
			pc->NotifyAnimationGraph("blockStop");
			rewards::OnParry(pc);
		}
		g_parried = {};
		health = Health(pc);
		if (g_busy > 0 && Cfg().invulnerable && !pc->IsDead() && health < g_critHealth) ChangeHealth(pc, g_critHealth - health);
		g_lastHealth = Health(pc);
	}

	struct HitSink : RE::BSTEventSink<RE::TESHitEvent> {
		RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* e, RE::BSTEventSource<RE::TESHitEvent>*) override
		{
			if (e && e->target && e->cause && e->projectile) {
				auto* shooter = e->cause->As<RE::Actor>();
				auto* pc = RE::PlayerCharacter::GetSingleton();
				if (shooter && pc && shooter != pc && e->target->As<RE::Actor>() == pc) {
					std::scoped_lock l(g_lock);
					rewards::OnProjectile(pc, shooter, e->source);
				}
			} else if (e && e->target && e->cause) {
				auto* victim = e->target->As<RE::Actor>();
				auto* attacker = e->cause->As<RE::Actor>();
				if (victim && attacker && victim != attacker) {
					std::scoped_lock l(g_lock);
					OnHit(victim, attacker, e->flags.any(RE::TESHitEvent::Flag::kHitBlocked));
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	bool g_controlsSeen = false;
	bool g_swallow = false;

	// 입력 훅(PlayerControls). AttackBlockHandler vtable 훅은 1.7.104 에서 호출되지 않았다.
	struct ControlsHook {
		static RE::BSEventNotifyControl thunk(RE::BSTEventSink<RE::InputEvent*>* sink, RE::InputEvent* const* list,
			RE::BSTEventSource<RE::InputEvent*>* source)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* ui = RE::UI::GetSingleton();
			auto* events = RE::UserEvents::GetSingleton();
			if (list && pc && ui && events && !ui->GameIsPaused()) {
				std::scoped_lock l(g_lock);
				if (!g_controlsSeen) {
					g_controlsSeen = true;
					SKSE::log::info("[diag] controls hook OK");
				}
				for (auto* e = *list; e; e = e->next) {
					auto* button = e->AsButtonEvent();
					if (!button || button->QUserEvent() != events->rightAttack) continue;
					if (button->IsDown()) {
						SKSE::log::info("[diag] attack button");
						if (pc->IsBlocking()) g_bash = 0.8f;  // 방어 중 공격 = 배쉬
						g_swallow = TryCritical(pc);
					}
					if (g_swallow || g_busy > 0) {
						if (button->IsUp()) g_swallow = false;
						button->userEvent = "";  // 게임이 약/강공격으로 처리하지 않게
					}
				}
			}
			return original(sink, list, source);
		}
		static inline REL::Relocation<decltype(thunk)> original;
	};

	struct InputSink : RE::BSTEventSink<RE::InputEvent*> {
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* list, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			auto* ui = RE::UI::GetSingleton();
			auto* events = RE::UserEvents::GetSingleton();
			if (!list || !events || !ui || ui->GameIsPaused()) return RE::BSEventNotifyControl::kContinue;
			for (auto* e = *list; e; e = e->next) {
				auto* button = e->AsButtonEvent();
				if (Cfg().hookInput && !g_controlsSeen && button && button->IsDown() && button->QUserEvent() == events->rightAttack) {
					std::scoped_lock l(g_lock);
					SKSE::log::info("[diag] attack button");
					g_attackPressed = true;
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	struct UpdateHook {
		static void thunk(RE::PlayerCharacter* self, float dt)
		{
			original(self, dt);
			static bool first = true;
			if (first) {
				first = false;
				SKSE::log::info("[diag] player update hook OK");
			}
			std::scoped_lock l(g_lock);
			ApplyPending(self);
			fx::Update(self);
			guard::Update(self, dt);
			rewards::Update(self, dt, g_busy > 0);
			if (std::exchange(g_attackPressed, false) && dt > 0) TryCritical(self);
			Update(self, dt);
		}
		static inline REL::Relocation<decltype(thunk)> original;
	};
}

// 모션 중인 NPC 는 체력이 남아 있는 한 다른 처형/즉사로 죽지 않는다 (Diag.cpp 의 KillImpl 훅)
bool IsProtected(RE::Actor* a)
{
	std::scoped_lock l(g_lock);
	return InCritical(a->GetHandle());
}

// vtable 훅만 사용(함수 내부 오프셋 의존 없음). 사망 함수 훅은 Diag.cpp.
void InstallHooks()
{
	REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
	if (Cfg().hookUpdate) UpdateHook::original = player.write_vfunc(0xAD, UpdateHook::thunk);
	REL::Relocation<std::uintptr_t> controls{ RE::VTABLE_PlayerControls[0] };
	if (Cfg().hookInput) ControlsHook::original = controls.write_vfunc(0x1, ControlsHook::thunk);
	SKSE::log::info("[diag] hooks: input={} update={} kill={}", static_cast<bool>(Cfg().hookInput), static_cast<bool>(Cfg().hookUpdate), static_cast<bool>(Cfg().hookKill));
	static HitSink hitSink;
	static InputSink inputSink;
	if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) holder->AddEventSink<RE::TESHitEvent>(&hitSink);
	if (auto* input = RE::BSInputDeviceManager::GetSingleton()) input->AddEventSink(&inputSink);
	std::error_code ec;
	g_injector = std::filesystem::exists("Data/SKSE/Plugins/AnimationInjector.dll", ec);
	if (!g_injector) SKSE::log::error("Animation Injector not found: 뒤잡/앞잡 비활성화");
	fx::Init();
	rewards::Init();
	diag::Install();
}

void Reset()
{
	std::scoped_lock l(g_lock);
	g_crits.clear();
	g_groggy.clear();
	g_cooldown.clear();
	g_blockHits.clear();
	g_affected.clear();
	g_blockTime = g_whiff = g_bash = g_busy = g_lastHealth = g_critHealth = 0;
	g_wasBlocking = g_windowOpen = g_attackPressed = g_swallow = false;
	g_parried = {};
	SetPlayerGhost(false);
	fx::Reset();
	rewards::Reset();
	guard::Reset();
}

// 저장 직전: 처치 예정이던 NPC 는 죽이지 않고 상태만 비운다
void ReleaseAll() { Reset(); }
}
