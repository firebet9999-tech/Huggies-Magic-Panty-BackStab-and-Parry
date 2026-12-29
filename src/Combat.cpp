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
		if (Cfg().notify) RE::DebugNotification(text);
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
		if (!PlayStrike(pc)) {
			Place(pc, oldPos, oldHeading);
			SKSE::log::warn("strike animation rejected");
			return false;
		}

		g_crit = { true, kind, target->GetHandle(), newPos, victimPos, p.heading, heading };
		// 처리 중에는 그로기 타이머에서 제외
		std::erase_if(g_groggy, [&](const Groggy& g) { return g.actor == g_crit.victim; });
		if (kind == Kind::kBackstab) {
			target->NotifyAnimationGraph("attackStop");
			target->NotifyAnimationGraph("staggerStart");
		}
		return true;
	}

	void FinishVictim(RE::PlayerCharacter* pc, RE::Actor* victim)
	{
		if (g_crit.victimReleased) return;
		g_crit.victimReleased = true;
		if (g_crit.kind == Kind::kRiposte) EndGroggyAnim(victim);
		if (!victim || victim->IsDead()) return;
		auto* process = pc->GetActorRuntimeData().currentProcess;
		if (g_crit.hitTime >= 0 && process && Cfg().knockForce.value > 0)
			process->KnockExplosion(victim, pc->GetPosition(), Cfg().knockForce.value);
		g_cooldown.push_back({ g_crit.victim, Cfg().cooldown.value });
	}

	void Update(RE::PlayerCharacter* pc, float dt)
	{
		if (dt <= 0) return;

		if (g_refund > 0) {
			if (!pc->IsDead())
				pc->AsActorValueOwner()->RestoreActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth, g_refund);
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

		if (attacker == pc && g_crit.active && g_crit.hitTime < 0 && victim->GetHandle() == g_crit.victim) {
			g_crit.hitTime = g_crit.time;
			const float mult = g_crit.kind == Kind::kBackstab ? Cfg().backstabMult.value : Cfg().riposteMult.value;
			const float extra = core::ExtraDamage(amount, mult);
			if (extra > 0)
				victim->AsActorValueOwner()->RestoreActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth, -extra);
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

void InstallHooks()
{
	REL::Relocation<std::uintptr_t> character{ RE::VTABLE_Character[0] };
	HealthHook<0>::original = character.write_vfunc(0x104, HealthHook<0>::thunk);
	REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
	HealthHook<1>::original = player.write_vfunc(0x104, HealthHook<1>::thunk);
	UpdateHook::original = player.write_vfunc(0xAD, UpdateHook::thunk);
	REL::Relocation<std::uintptr_t> attack{ RE::VTABLE_AttackBlockHandler[0] };
	AttackHook::original = attack.write_vfunc(0x4, AttackHook::thunk);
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
	if (g_crit.active && g_crit.kind == Kind::kRiposte && !g_crit.victimReleased) EndGroggyAnim(g_crit.victim.get().get());
	g_crit = {};
}
}
