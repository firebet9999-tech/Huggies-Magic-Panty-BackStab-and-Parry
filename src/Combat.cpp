#include "PCH.h"
#include "Combat.h"
#include "Core.h"
#include "Settings.h"

namespace combat {
namespace {
	enum class Kind { kBackstab, kRiposte };

	struct Critical {
		bool active = false;
		Kind kind{};
		RE::ActorHandle victim;
		RE::NiPoint3 attackerPos, victimPos;
		float attackerHeading = 0, victimHeading = 0;
		float time = 0, hitTime = -1;
		bool victimReleased = false;
		bool paired = false;
		bool madeEssential = false;
	};
	struct Timed { RE::ActorHandle actor; float left; };
	struct Groggy { RE::ActorHandle actor; float left; float delay; RE::NiPoint3 pos; float heading; bool started; };

	std::recursive_mutex g_lock;
	Critical g_crit;
	std::vector<Groggy> g_groggy;
	std::vector<Timed> g_cooldown;
	float g_blockTime = 0, g_whiff = 0, g_refund = 0;
	bool g_wasBlocking = false, g_windowOpen = false, g_swallowAttack = false;

	Settings& Cfg() { return Settings::Get(); }

	void Msg(const char* text)
	{
		if (Cfg().notify) RE::SendHUDMessage::ShowHUDMessage(text);
	}

	core::Vec2 XY(const RE::NiPoint3& p) { return { p.x, p.y }; }

	bool Usable(RE::Actor* a)
	{
		return a && !a->IsDead() && a->Is3DLoaded() && !a->IsOnMount() && !a->IsBleedingOut() &&
		       !a->AsActorState()->IsSwimming() &&
		       a->AsActorState()->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal;
	}

	// 블리드아웃/넉다운 동작이 보장되는 인간형 골격만
	bool Humanoid(RE::Actor* a)
	{
		return !a->IsChild() && (a->HasKeywordString("ActorTypeNPC") || a->HasKeywordString("ActorTypeUndead"));
	}

	RE::TESObjectWEAP* MeleeWeapon(RE::Actor* a)
	{
		auto* obj = a->GetEquippedObject(false);
		auto* w = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
		if (!w || w->IsBow() || w->IsCrossbow() || w->IsStaff() || w->IsHandToHandMelee()) return nullptr;
		return w;
	}

	float SnapDistance(RE::TESObjectWEAP* w)
	{
		if (w->IsOneHandedDagger()) return Cfg().distDagger.value;
		if (w->IsTwoHandedSword() || w->IsTwoHandedAxe()) return Cfg().dist2H.value;
		return Cfg().dist1H.value;
	}

	void Place(RE::Actor* a, const RE::NiPoint3& pos, float heading)
	{
		a->data.angle.z = heading;
		a->SetPosition(pos, true);
	}

	RE::TESIdleForm* g_sneakIdle = nullptr;
	RE::TESIdleForm* g_backIdle = nullptr;

	std::string Lower(const char* s)
	{
		std::string out = s ? s : "";
		for (auto& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		return out;
	}

	RE::TESIdleForm* PairedIdle(RE::PlayerCharacter* pc, RE::Actor* target, RE::TESObjectWEAP* w)
	{
		const int m = static_cast<int>(Cfg().motion.value + 0.5f);
		if (m >= 2 || !(w->IsOneHandedSword() || w->IsOneHandedDagger())) return nullptr;
		if (!target->HasKeywordString("ActorTypeNPC") || !pc->HasKeywordString("ActorTypeNPC")) return nullptr;
		return m == 0 && g_sneakIdle ? g_sneakIdle : g_backIdle;
	}

	// 페어 모션 중 엔진이 죽이려 해도 죽지 않게 임시로 essential 처리
	void RestoreMortality(RE::Actor* victim)
	{
		if (g_crit.madeEssential && victim)
			victim->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential);
		g_crit.madeEssential = false;
	}

	// 페어 모션은 타격 판정이 없으므로 게임의 HitData 로 일반 공격 데미지를 계산
	void Stab(RE::PlayerCharacter* pc, RE::Actor* victim)
	{
		g_crit.hitTime = g_crit.time;
		RestoreMortality(victim);
		RE::HitData hit{};
		hit.Populate(pc, victim, pc->GetEquippedEntryData(false));
		float diff = 1.0f;
		if (auto* prefs = RE::INIPrefSettingCollection::GetSingleton()) {
			if (auto* s = prefs->GetSetting("iDifficulty:GamePlay")) {
				const char* names[] = { "fDiffMultHPByPCVE", "fDiffMultHPByPCE", "fDiffMultHPByPCN", "fDiffMultHPByPCH", "fDiffMultHPByPCVH", "fDiffMultHPByPCL" };
				const int d = std::clamp(static_cast<int>(s->data.i), 0, 5);
				if (auto* gs = RE::GameSettingCollection::GetSingleton())
					if (auto* m = gs->GetSetting(names[d])) diff = m->data.f;
			}
		}
		const float total = std::fabs(hit.totalDamage) * diff * Cfg().backstabMult.value;
		victim->AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, -total);
		Msg("Backstab!");
		if (Cfg().debug) SKSE::log::info("paired stab: base={:.1f} difficulty={:.2f} total={:.1f}", hit.totalDamage, diff, total);
	}

	void EndGroggyAnim(RE::Actor* a)
	{
		if (a && !a->IsDead()) a->NotifyAnimationGraph("BleedOutStop");
	}

	// 전방 공격 모션 시작. attackData 를 지정해야 엔진이 히트 판정/데미지를 계산한다
	bool PlayStrike(RE::PlayerCharacter* pc)
	{
		const RE::BSFixedString event("attackPowerStartInPlace");
		auto* race = pc->GetRace();
		auto* process = pc->GetActorRuntimeData().currentProcess;
		if (!race || !race->attackDataMap || !process || !process->high) return false;
		auto& map = race->attackDataMap->attackDataMap;
		const auto it = map.find(event);
		if (it == map.end()) return false;
		process->high->attackData = it->second;
		return pc->NotifyAnimationGraph(event);
	}

	// 대상을 고르고 처리를 시작. false 면 평소 공격이 나간다
	bool TryCritical(RE::PlayerCharacter* pc)
	{
		if (g_crit.active) return true;
		if (!Usable(pc) || pc->IsAttacking() || pc->IsBlocking() || !pc->AsActorState()->IsWeaponDrawn()) return false;
		auto* weapon = MeleeWeapon(pc);
		auto* lists = RE::ProcessLists::GetSingleton();
		if (!weapon || !lists) return false;

		const auto pcPos = pc->GetPosition();
		float best = Cfg().range.value;
		RE::NiPointer<RE::Actor> target;
		Kind kind{};

		for (auto& handle : lists->highActorHandles) {
			auto actor = handle.get();
			if (!actor || actor.get() == pc || !Usable(actor.get()) || !Humanoid(actor.get())) continue;
			const auto pos = actor->GetPosition();
			const float d = core::Distance(XY(pcPos), XY(pos));
			if (d >= best || std::fabs(pos.z - pcPos.z) > 48.0f) continue;
			if (!core::InCone(XY(pcPos), pc->data.angle.z, XY(pos), 120.0f, false)) continue;

			const bool groggy = std::ranges::any_of(g_groggy, [&](const Groggy& g) { return g.started && g.actor == handle; });
			const bool cooling = std::ranges::any_of(g_cooldown, [&](const Timed& t) { return t.actor == handle; });
			Kind k;
			if (groggy && Cfg().parryOn && core::InCone(XY(pos), actor->data.angle.z, XY(pcPos), Cfg().frontCone.value, false))
				k = Kind::kRiposte;
			else if (!groggy && !cooling && Cfg().backstabOn && core::InCone(XY(pos), actor->data.angle.z, XY(pcPos), Cfg().behindCone.value, true) &&
					 (!Cfg().hostileOnly || actor->IsHostileToActor(pc)))
				k = Kind::kBackstab;
			else
				continue;

			bool unused = false;
			if (!pc->HasLineOfSight(actor.get(), unused)) continue;
			best = d;
			target = actor;
			kind = k;
		}
		if (!target) return false;

		const auto victimPos = target->GetPosition();
		const float heading = target->data.angle.z;
		const auto p = core::Align(XY(victimPos), heading, SnapDistance(weapon), kind == Kind::kBackstab);

		const auto oldPos = pcPos;
		const float oldHeading = pc->data.angle.z;
		const RE::NiPoint3 newPos{ p.pos.x, p.pos.y, pcPos.z };
		Place(pc, newPos, p.heading);
		auto* idle = kind == Kind::kBackstab ? PairedIdle(pc, target.get(), weapon) : nullptr;
		bool paired = false;
		bool madeEssential = false;
		if (idle) {
			auto& flags = target->GetActorRuntimeData().boolFlags;
			if (!flags.all(RE::Actor::BOOL_FLAGS::kEssential)) {
				flags.set(RE::Actor::BOOL_FLAGS::kEssential);
				madeEssential = true;
			}
			auto* process = pc->GetActorRuntimeData().currentProcess;
			paired = process && process->SetupSpecialIdle(pc, RE::DEFAULT_OBJECT::kActionIdle, idle, false, false, target.get());
			if (!paired) {
				if (madeEssential) flags.reset(RE::Actor::BOOL_FLAGS::kEssential);
				madeEssential = false;
				SKSE::log::warn("paired idle rejected, using power attack");
			}
		}
		if (!paired && !PlayStrike(pc)) {
			Place(pc, oldPos, oldHeading);
			SKSE::log::warn("strike animation rejected");
			return false;
		}

		g_crit = { true, kind, target->GetHandle(), newPos, victimPos, p.heading, heading };
		g_crit.paired = paired;
		g_crit.madeEssential = madeEssential;
		// 처리 중에는 그로기 타이머에서 제외
		std::erase_if(g_groggy, [&](const Groggy& g) { return g.actor == g_crit.victim; });
		if (kind == Kind::kBackstab && !paired) {
			target->NotifyAnimationGraph("attackStop");
			target->NotifyAnimationGraph("staggerStart");
		}
		return true;
	}

	void FinishVictim(RE::PlayerCharacter* pc, RE::Actor* victim)
	{
		if (g_crit.victimReleased) return;
		g_crit.victimReleased = true;
		RestoreMortality(victim);
		if (g_crit.kind == Kind::kRiposte) EndGroggyAnim(victim);
		if (!victim || victim->IsDead()) return;
		auto* process = pc->GetActorRuntimeData().currentProcess;
		const float force = g_crit.paired ? Cfg().launchForce.value.load() : Cfg().knockForce.value.load();
		if (g_crit.hitTime >= 0 && process && force > 0) {
			if (g_crit.paired) victim->NotifyAnimationGraph("PairEnd");
			process->KnockExplosion(victim, pc->GetPosition(), force);
		}
		g_cooldown.push_back({ g_crit.victim, Cfg().cooldown.value });
	}

	void Update(RE::PlayerCharacter* pc, float dt)
	{
		if (dt <= 0) return;

		if (g_refund > 0) {
			if (!pc->IsDead())
				pc->AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, g_refund);
			g_refund = 0;
		}

		// 패링 창: 방어를 시작한 순간부터
		const bool blocking = pc->IsBlocking();
		g_whiff = std::max(0.0f, g_whiff - dt);
		if (blocking && !g_wasBlocking) {
			g_windowOpen = g_whiff <= 0;
			g_blockTime = 0;
		} else if (!blocking && g_wasBlocking && g_windowOpen) {
			g_whiff = Cfg().parryCooldown.value;
			g_windowOpen = false;
		}
		if (blocking) g_blockTime += dt;
		g_wasBlocking = blocking;

		for (auto& t : g_cooldown) t.left -= dt;
		std::erase_if(g_cooldown, [](const Timed& t) { return t.left <= 0; });

		std::erase_if(g_groggy, [&](Groggy& g) {
			auto a = g.actor.get();
			if (!a || a->IsDead() || !a->Is3DLoaded() || a->AsActorState()->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) return true;
			if (!g.started) {
				g.delay -= dt;
				if (g.delay > 0) return false;
				a->NotifyAnimationGraph("attackStop");
				a->NotifyAnimationGraph("staggerStop");
				a->NotifyAnimationGraph("BleedOutStart");
				g.started = true;
				g.pos = a->GetPosition();
				g.heading = a->data.angle.z;
				return false;
			}
			g.left -= dt;
			if (g.left <= 0) {
				EndGroggyAnim(a.get());
				return true;
			}
			Place(a.get(), g.pos, g.heading);
			return false;
		});

		if (!g_crit.active) return;
		g_crit.time += dt;
		auto victim = g_crit.victim.get();
		const bool lost = !victim || !victim->Is3DLoaded() || pc->IsDead() || pc->AsActorState()->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal;
		if (g_crit.paired) {
			// 위치 동기화는 엔진이 담당하므로 고정하지 않는다
			if (!lost && g_crit.hitTime < 0 && g_crit.time >= Cfg().stabTime.value) Stab(pc, victim.get());
			const float end = std::max(Cfg().launchTime.value.load(), Cfg().stabTime.value + 0.1f);
			if (lost || g_crit.time >= end) {
				FinishVictim(pc, victim.get());
				g_crit = {};
			}
			return;
		}
		const bool done = g_crit.time >= Cfg().lockSeconds.value;

		if (!lost && !g_crit.victimReleased && g_crit.hitTime >= 0 && g_crit.time - g_crit.hitTime >= Cfg().knockDelay.value)
			FinishVictim(pc, victim.get());

		if (lost || done) {
			FinishVictim(pc, victim.get());
			if (Cfg().debug && g_crit.hitTime < 0) SKSE::log::info("critical ended without a hit");
			g_crit = {};
			return;
		}
		Place(pc, g_crit.attackerPos, g_crit.attackerHeading);
		if (!g_crit.victimReleased && !victim->IsDead()) Place(victim.get(), g_crit.victimPos, g_crit.victimHeading);
	}

	void OnHealthDamage(RE::Actor* victim, RE::Actor* attacker, float damage)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc || !victim || !attacker || victim == attacker) return;
		const float amount = std::fabs(damage);
		if (amount <= 0) return;

		if (victim == pc) {
			if (g_crit.active && Cfg().invulnerable) {
				g_refund += amount;
				return;
			}
			if (!Cfg().parryOn || !g_windowOpen || !pc->IsBlocking() || g_blockTime > Cfg().parryWindow.value) return;
			if (!attacker->IsAttacking() || !MeleeWeapon(attacker)) return;
			const auto a = XY(attacker->GetPosition()), p = XY(pc->GetPosition());
			if (core::Distance(a, p) > 260.0f || !core::InCone(p, pc->data.angle.z, a, 140.0f, false)) return;
			g_refund += amount;
			g_windowOpen = false;  // 방어 1회당 패링 1회
			if (Humanoid(attacker) && Usable(attacker)) {
				const auto h = attacker->GetHandle();
				std::erase_if(g_groggy, [&](const Groggy& g) { return g.actor == h; });
				g_groggy.push_back({ h, Cfg().groggy.value, 0.1f, {}, 0, false });
				Msg("Parry!");
			}
			return;
		}

		if (attacker == pc && g_crit.active && !g_crit.paired && g_crit.hitTime < 0 && victim->GetHandle() == g_crit.victim) {
			g_crit.hitTime = g_crit.time;
			const float mult = g_crit.kind == Kind::kBackstab ? Cfg().backstabMult.value : Cfg().riposteMult.value;
			const float extra = core::ExtraDamage(amount, mult);
			if (extra > 0)
				victim->AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, -extra);
			Msg(g_crit.kind == Kind::kBackstab ? "Backstab!" : "Riposte!");
			if (Cfg().debug) SKSE::log::info("critical: base={:.1f} extra={:.1f} x{:.2f}", amount, extra, mult);
		}
	}

	// vtable 훅만 사용 (함수 내부 오프셋 의존 없음)
	template <int ID>
	struct HealthHook {
		static void thunk(RE::Actor* self, RE::Actor* attacker, float damage)
		{
			{
				std::scoped_lock l(g_lock);
				OnHealthDamage(self, attacker, damage);
			}
			original(self, attacker, damage);
		}
		static inline REL::Relocation<decltype(thunk)> original;
	};

	struct UpdateHook {
		static void thunk(RE::PlayerCharacter* self, float dt)
		{
			original(self, dt);
			std::scoped_lock l(g_lock);
			Update(self, dt);
		}
		static inline REL::Relocation<decltype(thunk)> original;
	};

	// 처리 중인 두 캐릭터의 KillActor 만 무시
	template <int ID>
	struct AnimHook {
		static RE::BSEventNotifyControl thunk(RE::BSTEventSink<RE::BSAnimationGraphEvent>* sink,
			const RE::BSAnimationGraphEvent* event, RE::BSTEventSource<RE::BSAnimationGraphEvent>* source)
		{
			if (event && event->holder) {
				std::scoped_lock l(g_lock);
				if (g_crit.active && g_crit.paired && Lower(event->tag.c_str()) == "killactor") {
					auto victim = g_crit.victim.get();
					if (event->holder == victim.get() || event->holder == RE::PlayerCharacter::GetSingleton()) {
						if (Cfg().debug) SKSE::log::info("blocked KillActor");
						return RE::BSEventNotifyControl::kContinue;
					}
				}
			}
			return original(sink, event, source);
		}
		static inline REL::Relocation<decltype(thunk)> original;
	};

	struct AttackHook {
		static void thunk(RE::AttackBlockHandler* self, RE::ButtonEvent* event, RE::PlayerControlsData* data)
		{
			auto* pc = RE::PlayerCharacter::GetSingleton();
			auto* events = RE::UserEvents::GetSingleton();
			if (pc && events && event && event->QUserEvent() == events->rightAttack) {
				std::scoped_lock l(g_lock);
				if (event->IsDown()) g_swallowAttack = TryCritical(pc);
				if (g_swallowAttack || g_crit.active) {
					if (event->IsUp()) g_swallowAttack = false;
					return;
				}
			}
			original(self, event, data);
		}
		static inline REL::Relocation<decltype(thunk)> original;
	};
}

namespace {
	void FindIdles()
	{
		g_backIdle = RE::TESForm::LookupByID<RE::TESIdleForm>(0x000F465A);  // pa_1HMKillMoveBackStab
		const auto& [map, lock] = RE::TESForm::GetAllForms();
		RE::BSReadLockGuard guard{ lock };
		if (!map) return;
		for (auto& [id, form] : *map) {
			if (!form || !form->Is(RE::FormType::Idle)) continue;
			const auto name = Lower(form->GetFormEditorID());
			if (name.find("back") == std::string::npos || name.find("kill") == std::string::npos) continue;
			SKSE::log::info("idle candidate {:08X} {}", id, form->GetFormEditorID());
			if (name.starts_with("pa_1hm") && name.find("sneak") != std::string::npos) g_sneakIdle = form->As<RE::TESIdleForm>();
		}
		SKSE::log::info("sneak idle: {}, backstab idle: {}", g_sneakIdle != nullptr, g_backIdle != nullptr);
	}
}

void InstallHooks()
{
	REL::Relocation<std::uintptr_t> character{ RE::VTABLE_Character[0] };
	HealthHook<0>::original = character.write_vfunc(0x104, HealthHook<0>::thunk);
	REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
	HealthHook<1>::original = player.write_vfunc(0x104, HealthHook<1>::thunk);
	UpdateHook::original = player.write_vfunc(0xAD, UpdateHook::thunk);
	REL::Relocation<std::uintptr_t> attack{ RE::VTABLE_AttackBlockHandler[0] };
	AttackHook::original = attack.write_vfunc(0x4, AttackHook::thunk);
	REL::Relocation<std::uintptr_t> npcAnim{ RE::VTABLE_Character[2] };
	AnimHook<0>::original = npcAnim.write_vfunc(0x1, AnimHook<0>::thunk);
	REL::Relocation<std::uintptr_t> pcAnim{ RE::VTABLE_PlayerCharacter[2] };
	AnimHook<1>::original = pcAnim.write_vfunc(0x1, AnimHook<1>::thunk);
	FindIdles();
}

void Reset()
{
	std::scoped_lock l(g_lock);
	g_crit = {};
	g_groggy.clear();
	g_cooldown.clear();
	g_blockTime = g_whiff = g_refund = 0;
	g_wasBlocking = g_windowOpen = g_swallowAttack = false;
}

void ReleaseAll()
{
	std::scoped_lock l(g_lock);
	for (auto& g : g_groggy)
		if (g.started) EndGroggyAnim(g.actor.get().get());
	g_groggy.clear();
	RestoreMortality(g_crit.victim.get().get());
	if (g_crit.active && g_crit.kind == Kind::kRiposte && !g_crit.victimReleased) EndGroggyAnim(g_crit.victim.get().get());
	g_crit = {};
}
}
