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
		float stabAt = 0;
	};
	struct Timed { RE::ActorHandle actor; float left; };
	struct Groggy { RE::ActorHandle actor; float left; float delay; RE::NiPoint3 pos; float heading; bool started; };

	std::recursive_mutex g_lock;
	Critical g_crit;
	std::vector<Groggy> g_groggy;
	std::vector<Timed> g_cooldown;
	float g_blockTime = 0, g_whiff = 0;
	bool g_wasBlocking = false, g_windowOpen = false;
	bool g_attackPressed = false;
	float g_lastHealth = 0, g_victimHealth = 0, g_critHealth = 0;
	RE::ActorHandle g_parried;

	Settings& Cfg() { return Settings::Get(); }

	void Msg(const char* text)
	{
		if (Cfg().notify) RE::SendHUDMessage::ShowHUDMessage(text);
	}

	core::Vec2 XY(const RE::NiPoint3& p) { return { p.x, p.y }; }

	float Health(RE::Actor* a) { return a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth); }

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
	// 0 = 한손, 1 = 양손검, 2 = 전투도끼/워해머
	std::vector<RE::TESIdleForm*> g_pool[3];

	int Category(RE::TESObjectWEAP* w)
	{
		return w->IsTwoHandedSword() ? 1 : w->IsTwoHandedAxe() ? 2 : 0;
	}

	std::string Lower(const char* s)
	{
		std::string out = s ? s : "";
		for (auto& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		return out;
	}

	RE::TESIdleForm* PairedIdle(RE::PlayerCharacter* pc, RE::Actor* target, RE::TESObjectWEAP* w, Kind kind)
	{
		const int m = static_cast<int>(Cfg().motion.value + 0.5f);
		if (m >= 2) return nullptr;
		if (!target->HasKeywordString("ActorTypeNPC") || !pc->HasKeywordString("ActorTypeNPC")) return nullptr;
		// 한손검/단검 백스탭은 지정 모션 고정
		if (kind == Kind::kBackstab && (w->IsOneHandedSword() || w->IsOneHandedDagger())) {
			auto* idle = m == 0 && g_sneakIdle ? g_sneakIdle : g_backIdle;
			if (idle) return idle;
		}
		const int cat = Category(w);
		const auto& pool = g_pool[cat];
		if (pool.empty()) return nullptr;
		const float cfg = cat == 1 ? Cfg().idle2HM.value.load() : cat == 2 ? Cfg().idle2HW.value.load() : Cfg().idle1H.value.load();
		int index = static_cast<int>(std::lround(cfg));
		if (index < 0 || index >= static_cast<int>(pool.size())) {
			static std::mt19937 rng{ std::random_device{}() };
			index = std::uniform_int_distribution<int>(0, static_cast<int>(pool.size()) - 1)(rng);
		}
		if (Cfg().debug) SKSE::log::info("pool {} #{} {}", cat, index, pool[index]->GetFormEditorID());
		return pool[index];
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
		const float mult = g_crit.kind == Kind::kBackstab ? Cfg().backstabMult.value.load() : Cfg().riposteMult.value.load();
		const float total = std::fabs(hit.totalDamage) * diff * mult;
		victim->AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, -total);
		Msg(g_crit.kind == Kind::kBackstab ? "Backstab!" : "Riposte!");
		if (Cfg().debug) SKSE::log::info("paired stab: base={:.1f} difficulty={:.2f} total={:.1f}", hit.totalDamage, diff, total);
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
		RE::PlaySound("UISkillIncreaseSD");
		if (auto* shader = ParryShader())
			a->ApplyEffectShader(shader, seconds);
		else
			SKSE::log::warn("parry shader not found");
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
		const bool dbg = true;  // 진단용 빌드
		auto* weapon = MeleeWeapon(pc);
		auto* lists = RE::ProcessLists::GetSingleton();
		if (!Usable(pc) || pc->IsBlocking() || !pc->AsActorState()->IsWeaponDrawn() || !weapon || !lists) {
			if (dbg) SKSE::log::info("attack: player not ready (usable={} attacking={} blocking={} drawn={} melee={})",
				Usable(pc), pc->IsAttacking(), pc->IsBlocking(), pc->AsActorState()->IsWeaponDrawn(), weapon != nullptr);
			return false;
		}
		if (dbg) SKSE::log::info("attack: searching target");

		const auto pcPos = pc->GetPosition();
		float best = Cfg().range.value;
		RE::NiPointer<RE::Actor> target;
		Kind kind{};

		for (auto& handle : lists->highActorHandles) {
			auto actor = handle.get();
			if (!actor || actor.get() == pc || !Usable(actor.get()) || !Humanoid(actor.get())) continue;
			const auto pos = actor->GetPosition();
			const float d = core::Distance(XY(pcPos), XY(pos));
			if (dbg && d < 300.0f)
				SKSE::log::info("  {}: dist={:.0f} dz={:.0f} inFrontOfMe={} behindTarget={} hostile={}", actor->GetName(), d, pos.z - pcPos.z,
					core::InCone(XY(pcPos), pc->data.angle.z, XY(pos), 120.0f, false),
					core::InCone(XY(pos), actor->data.angle.z, XY(pcPos), Cfg().behindCone.value, true), actor->IsHostileToActor(pc));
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

		if (pc->IsAttacking()) pc->NotifyAnimationGraph("attackStop");
		g_victimHealth = Health(target.get());
		g_critHealth = Health(pc);

		const auto victimPos = target->GetPosition();
		const float heading = target->data.angle.z;
		const auto p = core::Align(XY(victimPos), heading, SnapDistance(weapon), kind == Kind::kBackstab);

		const auto oldPos = pcPos;
		const float oldHeading = pc->data.angle.z;
		const RE::NiPoint3 newPos{ p.pos.x, p.pos.y, pcPos.z };
		Place(pc, newPos, p.heading);
		auto* idle = PairedIdle(pc, target.get(), weapon, kind);
		if (idle) {
			if (kind == Kind::kRiposte) EndGroggyAnim(target.get());
			// 정면 모션이면 서로 마주보게 돌려 시작 시 튀는 것을 줄인다
			const bool backMotion = idle == g_sneakIdle || idle == g_backIdle ||
			                        Lower(idle->GetFormEditorID()).find("back") != std::string::npos;
			const float toAttacker = std::atan2(newPos.x - victimPos.x, newPos.y - victimPos.y);
			target->data.angle.z = backMotion ? toAttacker + core::kPi : toAttacker;
		}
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
		const int cat = Category(weapon);
		g_crit.stabAt = cat == 1 ? Cfg().stabTime2HM.value.load() : cat == 2 ? Cfg().stabTime2HW.value.load() : Cfg().stabTime.value.load();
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
		if (g_crit.kind == Kind::kRiposte && !g_crit.paired) EndGroggyAnim(victim);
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
				ShowGroggy(a.get(), g.left);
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
			if (!lost && g_crit.hitTime < 0 && g_crit.time >= g_crit.stabAt) Stab(pc, victim.get());
			const float end = g_crit.stabAt + Cfg().launchDelay.value;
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

	void OnHit(RE::Actor* victim, RE::Actor* attacker, bool blocked)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (!pc) return;
		if (victim == pc) {
			SKSE::log::info("[diag] player hit: blocked={} window={} blockTime={:.2f} melee={}", blocked, g_windowOpen, g_blockTime,
				MeleeWeapon(attacker) != nullptr);
			if (!Cfg().parryOn || !blocked || !g_windowOpen || g_blockTime > Cfg().parryWindow.value || !MeleeWeapon(attacker)) return;
			g_windowOpen = false;  // 방어 1회당 패링 1회
			if (Humanoid(attacker) && Usable(attacker)) g_parried = attacker->GetHandle();
			return;
		}
		if (attacker == pc && g_crit.active && !g_crit.paired && g_crit.hitTime < 0 && victim->GetHandle() == g_crit.victim)
			g_crit.hitTime = g_crit.time;  // 배율은 다음 Update 에서 적용
	}

	// 패링 성공 처리, 강공격 추가 데미지, 처리 중 무적
	void ApplyPending(RE::PlayerCharacter* pc)
	{
		auto* values = pc->AsActorValueOwner();
		float health = Health(pc);
		if (auto attacker = g_parried.get()) {
			if (!pc->IsDead() && g_lastHealth > health) values->RestoreActorValue(RE::ActorValue::kHealth, g_lastHealth - health);
			const auto h = g_parried;
			std::erase_if(g_groggy, [&](const Groggy& g) { return g.actor == h; });
			g_groggy.push_back({ h, Cfg().groggy.value, 0.1f, {}, 0, false });
			Msg("Parry!");
		}
		g_parried = {};
		health = Health(pc);
		if (g_crit.active && Cfg().invulnerable && !pc->IsDead() && health < g_critHealth)
			values->RestoreActorValue(RE::ActorValue::kHealth, g_critHealth - health);
		g_lastHealth = Health(pc);

		if (g_crit.active && !g_crit.paired && g_crit.hitTime >= 0 && g_victimHealth > 0) {
			auto victim = g_crit.victim.get();
			if (!victim) return;
			const float dealt = std::max(0.0f, g_victimHealth - Health(victim.get()));
			if (dealt <= 0) return;
			const float mult = g_crit.kind == Kind::kBackstab ? Cfg().backstabMult.value.load() : Cfg().riposteMult.value.load();
			victim->AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, -core::ExtraDamage(dealt, mult));
			g_victimHealth = 0;  // 한 번만
			Msg(g_crit.kind == Kind::kBackstab ? "Backstab!" : "Riposte!");
		}
	}

	struct HitSink : RE::BSTEventSink<RE::TESHitEvent> {
		RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* e, RE::BSTEventSource<RE::TESHitEvent>*) override
		{
			if (e && e->target && e->cause && !e->projectile) {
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

	struct InputSink : RE::BSTEventSink<RE::InputEvent*> {
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* list, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			auto* ui = RE::UI::GetSingleton();
			auto* events = RE::UserEvents::GetSingleton();
			if (!list || !events || !ui || ui->GameIsPaused()) return RE::BSEventNotifyControl::kContinue;
			for (auto* e = *list; e; e = e->next) {
				auto* button = e->AsButtonEvent();
				if (button && button->IsDown() && button->QUserEvent() == events->rightAttack) {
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
			if (std::exchange(g_attackPressed, false) && dt > 0) TryCritical(self);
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
			if (!name.starts_with("pa_") || name.find("kill") == std::string::npos) continue;
			auto* idle = form->As<RE::TESIdleForm>();
			if (name.starts_with("pa_1hm") && name.find("sneak") != std::string::npos && name.find("back") != std::string::npos) g_sneakIdle = idle;
			// 다른 골격, 참수, 은신, 블리드아웃 전용 모션은 제외
			const char* skip[] = { "sneak", "decap", "bleed", "bear", "dragon", "draugr", "falmer", "giant", "troll", "wolf", "saber", "sabre",
				"spider", "chaurus", "hagraven", "mammoth", "horker", "skeever", "centurion", "sphere", "spriggan", "atronach", "werewolf",
				"vamp", "ballista", "riekling", "boar", "netch", "lurker", "seeker", "benthic", "gargoyle", "horse", "mount", "dlc" };
			if (std::ranges::any_of(skip, [&](const char* x) { return name.find(x) != std::string::npos; })) continue;
			if (name.starts_with("pa_1hm")) g_pool[0].push_back(idle);
			else if (name.starts_with("pa_2hm")) g_pool[1].push_back(idle);
			else if (name.starts_with("pa_2hw")) g_pool[2].push_back(idle);
		}
		for (int cat = 0; cat < 3; ++cat) {
			std::ranges::sort(g_pool[cat], {}, [](RE::TESIdleForm* f) { return Lower(f->GetFormEditorID()); });
			for (std::size_t n = 0; n < g_pool[cat].size(); ++n)
				SKSE::log::info("pool {} #{} {}", cat, n, g_pool[cat][n]->GetFormEditorID());
		}
		SKSE::log::info("sneak idle: {}, backstab idle: {}", g_sneakIdle != nullptr, g_backIdle != nullptr);
	}
}

void InstallHooks()
{
	REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
	UpdateHook::original = player.write_vfunc(0xAD, UpdateHook::thunk);
	static HitSink hitSink;
	static InputSink inputSink;
	if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) holder->AddEventSink<RE::TESHitEvent>(&hitSink);
	if (auto* input = RE::BSInputDeviceManager::GetSingleton()) input->AddEventSink(&inputSink);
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
	g_blockTime = g_whiff = 0;
	g_wasBlocking = g_windowOpen = g_attackPressed = false;
	g_lastHealth = g_victimHealth = g_critHealth = 0;
	g_parried = {};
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
