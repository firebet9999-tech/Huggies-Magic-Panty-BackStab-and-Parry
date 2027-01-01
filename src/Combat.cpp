// HMP Combat 핵심: 뒤잡/앞잡(킬무브), 패링, 그로기. 작업 전 DEVNOTES.md 를 먼저 읽을 것.
// 흐름: ControlsHook(공격 입력) -> TryCritical -> Update(타격/종료) -> FinishVictim(날리기) -> UpdateRecover(기상)
// 모든 상태는 g_lock 으로 보호하며 시간 진행은 PlayerCharacter::Update 훅에서 한다.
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

	struct Critical {
		bool active = false;
		Kind kind{};
		RE::ActorHandle victim;
		RE::NiPoint3 attackerPos, victimPos;
		float attackerHeading = 0, victimHeading = 0;
		float time = 0, hitTime = -1;
		bool fxDone = false;
		bool victimReleased = false;
		bool paired = false;
		bool madeEssential = false;
		bool confirmed = false;  // 게임이 실제로 킬무브 상태에 들어갔는지
		float endAt = 0, length = 0;
		float stabAt = 0;
	};
	struct Timed { RE::ActorHandle actor; float left; };
	struct Groggy { RE::ActorHandle actor; float left; float delay; RE::NiPoint3 pos; float heading; bool started; float restagger = 1.2f; };

	// 날려진 NPC: 일어난 뒤까지 KillActor 차단 + 임시 essential
	struct Recover { RE::ActorHandle actor; float time = 0, stood = 0; bool madeEssential = false; float nextGetUp = -1; float rising = 0; bool cut = false; bool sheathed = false, redrawn = false; bool kicked = false; };
	std::vector<Recover> g_recover;

	std::recursive_mutex g_lock;
	Critical g_crit;
	std::vector<Groggy> g_groggy;
	std::vector<Timed> g_cooldown;
	float g_blockTime = 0, g_whiff = 0;
	float g_retry = 0;  // 앞잡 킬무브 재시도
	int g_retries = 0;
	bool g_wasBlocking = false, g_windowOpen = false;
	bool g_attackPressed = false;
	float g_lastHealth = 0, g_critHealth = 0;
	RE::ActorHandle g_parried;
	struct Affected { RE::ActorHandle actor; float idle = 0, age = 0, redraw = 0; int fixes = 0; };
	std::vector<Affected> g_affected;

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
	float g_bash = 0;      // 배쉬 직후에는 패링 불가
	float g_moveLock = 0;  // 킬무브 뒤 플레이어 여운
	struct Stamp { RE::ActorHandle actor; float left; };
	std::vector<Stamp> g_blockHits;  // 방어 타격 중복/연속 비틀거림 방지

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

	// "킬무브 중" 표시가 남으면 NPC 가 공격하지 않고 다음 페어 모션도 거부된다
	void ClearKillMove(RE::Actor* a)
	{
		if (a) a->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kIsInKillMove);
	}

	// 페어 모션의 공격 데이터/표시가 남으면 다음 일반 타격에 영향을 줄 수 있다
	void ClearAttackLeftovers(RE::PlayerCharacter* pc)
	{
		ClearKillMove(pc);
		if (pc->IsAttacking()) return;  // 진행 중인 공격 데이터는 건드리지 않음
		if (auto* process = pc->GetActorRuntimeData().currentProcess; process && process->high) process->high->attackData.reset();
	}

	bool g_ghost = false;
	float g_ghostLeft = 0;
	std::string g_motion;  // 마지막으로 재생한 모션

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

	RE::TESNPC* g_essentialBase = nullptr;
	RE::TESNPC* g_invulnBase = nullptr;

	// 모션 중인 NPC 를 무적 처리. 원래 무적/유령이던 대상은 건드리지 않는다
	void SetInvulnerable(RE::Actor* a)
	{
		using Flag = RE::ACTOR_BASE_DATA::Flag;
		auto* base = a->GetActorBase();
		if (!base || base->actorData.actorBaseFlags.any(Flag::kInvulnerable, Flag::kIsGhost)) return;
		base->actorData.actorBaseFlags.set(Flag::kInvulnerable, Flag::kIsGhost);
		g_invulnBase = base;
	}

	void ClearInvulnerable()
	{
		using Flag = RE::ACTOR_BASE_DATA::Flag;
		if (g_invulnBase) g_invulnBase->actorData.actorBaseFlags.reset(Flag::kInvulnerable, Flag::kIsGhost);
		g_invulnBase = nullptr;
	}
	const char* kBlockedFile = "Data/SKSE/Plugins/HMPCombat_blocked.txt";

	void SetBaseEssential(RE::Actor* a)
	{
		auto* base = a->GetActorBase();
		if (!base || base->actorData.actorBaseFlags.all(RE::ACTOR_BASE_DATA::Flag::kEssential)) return;
		base->actorData.actorBaseFlags.set(RE::ACTOR_BASE_DATA::Flag::kEssential);
		g_essentialBase = base;
	}

	void ClearBaseEssential()
	{
		if (g_essentialBase) g_essentialBase->actorData.actorBaseFlags.reset(RE::ACTOR_BASE_DATA::Flag::kEssential);
		g_essentialBase = nullptr;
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

	// 바닐라 페어 애니메이션 길이(초). 원본 hkx 에서 읽은 값
	float MotionLength(const RE::TESIdleForm* idle)
	{
		static constexpr std::pair<const char*, float> table[] = {
			{ "killmovebackstab", 3.17f }, { "killmovedualwielda", 2.50f }, { "killmoveshorta", 1.83f }, { "killmoveshortb", 2.67f },
			{ "killmoveshortc", 1.17f }, { "killmoveshortd", 2.10f }, { "sneakkillbacka", 2.50f }, { "2hmkillmovestaba", 2.50f }
		};
		const auto name = Lower(const_cast<RE::TESIdleForm*>(idle)->GetFormEditorID());
		for (const auto& [key, seconds] : table)
			if (name.ends_with(key)) return seconds;
		return 2.5f;
	}

	// 이 상황에서 쓸 수 있는 모션 목록
	std::vector<RE::TESIdleForm*> Candidates(RE::TESObjectWEAP* w, Kind kind)
	{
		const int cat = Category(w);
		auto pool = g_pool[cat].empty() && cat == 2 ? g_pool[1] : g_pool[cat];
		// 한손검/단검 앞잡은 ShortB, ShortD 만
		if (kind == Kind::kRiposte && (w->IsOneHandedSword() || w->IsOneHandedDagger())) {
			std::erase_if(pool, [](RE::TESIdleForm* f) {
				const auto name = Lower(f->GetFormEditorID());
				return !name.ends_with("killmoveshortb") && !name.ends_with("killmoveshortd");
			});
		}
		return pool;
	}

	RE::TESIdleForm* PairedIdle(RE::PlayerCharacter* pc, RE::Actor* target, RE::TESObjectWEAP* w, Kind kind)
	{
		const int m = static_cast<int>(Cfg().motion.value + 0.5f);
		if (!target->HasKeywordString("ActorTypeNPC") || !pc->HasKeywordString("ActorTypeNPC")) return nullptr;
		// 한손검/단검 백스탭은 지정 모션 고정
		if (kind == Kind::kBackstab && (w->IsOneHandedSword() || w->IsOneHandedDagger())) {
			auto* idle = m == 0 && g_sneakIdle ? g_sneakIdle : g_backIdle;
			if (idle) return idle;
		}
		const int cat = Category(w);
		const auto pool = Candidates(w, kind);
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
		ClearInvulnerable();
		ClearBaseEssential();
		if (g_crit.madeEssential && victim)
			victim->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential);
		g_crit.madeEssential = false;
	}

	// 페어 모션은 타격 판정이 없으므로 게임의 HitData 로 일반 공격 데미지를 계산
	// [핵심] 데미지. 직전 정상 타격 x 배율, 없으면 무기 공격력 x 방어도 x 난이도.
	// HitData.totalDamage 는 실제 타격보다 크게 나와 쓰지 않는다.
	void Stab(RE::PlayerCharacter* pc, RE::Actor* victim)
	{
		g_crit.hitTime = g_crit.time;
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
		const float mult = g_crit.kind == Kind::kBackstab ? Cfg().backstabMult.value.load() : Cfg().riposteMult.value.load();
		// 직전 일반 공격의 실제 피해 x 배율. 기록이 없으면 무기 공격력 기준
		const float reference = guard::ReferenceDamage(victim);
		// 게임의 HitData 값은 실제 타격보다 크게 나와 쓰지 않는다. 무기 공격력 기준
		float base2 = base;
		if (auto* obj = pc->GetEquippedObject(false))
			if (auto* weapon = obj->As<RE::TESObjectWEAP>())
				base2 = static_cast<float>(weapon->GetAttackDamage()) * (1.0f - armor);
		const float total = reference > 0 ? reference * mult : base2 * diff * mult;
		SKSE::log::info("[diag] critical reference={:.1f} base={:.1f} total={:.1f} health={:.1f}", reference, base2, total, Health(victim));
		const bool lethal = total >= Health(victim);
		if (lethal) RestoreMortality(victim);  // 진짜 치명타일 때만 죽을 수 있게
		rewards::OnCritical(pc);
		guard::Allow(victim);
		const float before = Health(victim);
		ChangeHealth(victim, -total);
		SKSE::log::info("[diag] health {:.1f} -> {:.1f}", before, Health(victim));
		if (Health(victim) <= 0.0f && !victim->IsDead() && !victim->IsEssential()) {
			victim->KillImpl(pc, total, true, true);
			SKSE::log::info("[diag] lethal: dead={}", victim->IsDead());
		}
		SKSE::log::info("[diag] stab: base={:.1f} difficulty={:.2f} total={:.1f}", hit.totalDamage, diff, total);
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

	void EndRecover(const Recover& r)
	{
		if (r.madeEssential) ClearBaseEssential();
		auto a = r.actor.get();
		if (a && r.madeEssential) a->GetActorRuntimeData().boolFlags.reset(RE::Actor::BOOL_FLAGS::kEssential);
	}

	// 날아간 NPC 의 기상: 일어나기 요청, 기상 동작 끝부분 자르기, AI 재평가.
	void UpdateRecover(float dt)
	{
		std::erase_if(g_recover, [&](Recover& r) {
			auto a = r.actor.get();
			if (!a || a->IsDead() || !a->Is3DLoaded()) { EndRecover(r); return true; }
			r.time += dt;
			if (r.nextGetUp < 0) r.nextGetUp = Cfg().getUpDelay.value;
			ClearKillMove(a.get());
			if (r.madeEssential && r.time > 1.0f) {
				EndRecover(r);
				r.madeEssential = false;
			}
			// 다음 프레임에도 서 있으면 한 번 더 넘어뜨린다
			if (!r.kicked && r.time >= 0.03f) {
				r.kicked = true;
				auto* pc = RE::PlayerCharacter::GetSingleton();
				auto* process = pc->GetActorRuntimeData().currentProcess;
				if (process && a->AsActorState()->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal)
					process->KnockExplosion(a.get(), pc->GetPosition(), 1.0f);
			}
			const auto knock = a->AsActorState()->GetKnockState();
			const bool rising = knock == RE::KNOCK_STATE_ENUM::kGetUp;
			if (rising && !r.cut) {
				// 일어나는 모션의 뒷부분을 잘라 바로 전투에 복귀
				r.rising += dt;
				const float cutAfter = Cfg().getUpCut.value;
				if (cutAfter > 0 && r.rising >= cutAfter) {
					a->NotifyAnimationGraph("GetUpExit");
					a->AsActorState()->actorState1.knockState = RE::KNOCK_STATE_ENUM::kNormal;
					r.cut = true;
					SKSE::log::info("[diag] get-up cut after {:.2f}s", r.rising);
				}
			}
			if (knock != RE::KNOCK_STATE_ENUM::kNormal) {
				r.stood = 0;
				if (!rising && r.time >= r.nextGetUp) {  // 일어나는 중에는 다시 요청하지 않음  // 일어설 때까지 반복 요청
					a->NotifyAnimationGraph("GetUpBegin");
					r.nextGetUp = r.time + 1.0f;  // 잦은 요청은 몸이 떨리는 원인
				}
			} else if (r.time > 0.5f) {
				// 남아 있는 페어 모션 상태를 초기화
				r.stood += dt;
				if (!r.redrawn && r.stood >= 0.5f) {
					r.redrawn = true;
					a->EvaluatePackage(false, true);  // AI 재설정
				}
			}
			if (r.stood < 5.0f && r.time < 20.0f) return false;
			SKSE::log::info("[diag] after get-up: combat={} drawn={} attackState={} attackDisabled={} killMove={}", a->IsInCombat(),
				a->AsActorState()->IsWeaponDrawn(), static_cast<int>(a->AsActorState()->GetAttackState()),
				a->GetActorRuntimeData().boolFlags.all(RE::Actor::BOOL_FLAGS::kAttackingDisabled), a->IsInKillMove());
			EndRecover(r);
			return true;
		});
	}

	bool Kneeling() { return Cfg().groggyStyle.value > 0.5f; }

	void StartGroggyAnim(RE::Actor* a)
	{
		if (Kneeling()) {
			a->NotifyAnimationGraph("BleedOutStart");
		} else {
			a->NotifyAnimationGraph("recoilStop");  // 방어당한 반동이 끝나길 기다리지 않는다
			a->SetGraphVariableFloat("staggerDirection", 0.0f);
			a->SetGraphVariableFloat("staggerMagnitude", 1.0f);
			a->NotifyAnimationGraph("staggerStart");
		}
	}

	void EndGroggyAnim(RE::Actor* a)
	{
		if (a && !a->IsDead()) a->NotifyAnimationGraph(Kneeling() ? "BleedOutStop" : "staggerStop");
	}

	// 대상을 고르고 처리를 시작. false 면 평소 공격이 나간다
	// [핵심] 대상 선택 + 킬무브 시작. true 를 반환하면 게임의 공격 입력을 먹는다.
	// 검증됨: 위치 이동은 반드시 SetupSpecialIdle "전"에. 후에 옮기면 모션이 약 3초 늦게 시작한다.
	// 주의: 재생 전에 IdleForceDefaultState 를 보내면 거부되고 NPC 가 공격을 멈출 수 있다.
	bool TryCritical(RE::PlayerCharacter* pc)
	{
		if (g_crit.active) return true;
		const bool dbg = true;  // 진단용 빌드
		auto* weapon = MeleeWeapon(pc);
		auto* lists = RE::ProcessLists::GetSingleton();
		// 패링 직후에는 아직 방어 자세이므로, 그로기 적이 있으면 방어 중에도 허용
		if (!Usable(pc) || (pc->IsBlocking() && g_groggy.empty()) || !pc->AsActorState()->IsWeaponDrawn() || !weapon || !lists) {
			if (dbg) SKSE::log::info("attack: player not ready (usable={} attacking={} blocking={} drawn={} melee={})",
				Usable(pc), pc->IsAttacking(), pc->IsBlocking(), pc->AsActorState()->IsWeaponDrawn(), weapon != nullptr);
			return false;
		}
		if (dbg) SKSE::log::info("attack: searching target");

		const auto pcPos = pc->GetPosition();
		float best = 100000.0f;
		RE::NiPointer<RE::Actor> target;
		Kind kind{};

		for (auto& handle : lists->highActorHandles) {
			auto actor = handle.get();
			if (!actor || actor.get() == pc || !Usable(actor.get()) || !actor->HasKeywordString("ActorTypeNPC")) continue;
			const auto pos = actor->GetPosition();
			const float d = core::Distance(XY(pcPos), XY(pos));
			if (dbg && d < 300.0f)
				SKSE::log::info("  {}: dist={:.0f} dz={:.0f} inFrontOfMe={} behindTarget={} hostile={}", actor->GetName(), d, pos.z - pcPos.z,
					core::InCone(XY(pcPos), pc->data.angle.z, XY(pos), 120.0f, false),
					core::InCone(XY(pos), actor->data.angle.z, XY(pcPos), Cfg().behindCone.value, true), actor->IsHostileToActor(pc));
			const bool groggy = Cfg().parryOn && std::ranges::any_of(g_groggy, [&](const Groggy& g) { return g.actor == handle; });
			if (!groggy && pc->IsBlocking()) continue;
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

		if (pc->IsAttacking()) pc->NotifyAnimationGraph("attackStop");
		g_critHealth = Health(pc);

		const auto victimPos = target->GetPosition();
		const float heading = target->data.angle.z;
		auto* idle = PairedIdle(pc, target.get(), weapon, kind);
		auto* process = pc->GetActorRuntimeData().currentProcess;
		if (!idle || !process) {
			SKSE::log::warn("no killmove for this weapon/target");
			return false;
		}
		// 위치는 반드시 모션을 재생하기 전에 맞춘다 (재생 후에 옮기면 시작이 몇 초 늦어짐)
		const auto oldPos = pcPos;
		const float oldHeading = pc->data.angle.z;
		const auto p = core::Align(XY(victimPos), heading, SnapDistance(weapon), kind == Kind::kBackstab);
		const RE::NiPoint3 newPos{ p.pos.x, p.pos.y, pcPos.z };
		Place(pc, newPos, p.heading);
		const bool backMotion = idle == g_sneakIdle || idle == g_backIdle ||
		                        Lower(idle->GetFormEditorID()).find("back") != std::string::npos;
		const float toAttacker = std::atan2(newPos.x - victimPos.x, newPos.y - victimPos.y);
		target->data.angle.z = backMotion ? toAttacker + core::kPi : toAttacker;

		bool madeEssential = false;
		auto& flags = target->GetActorRuntimeData().boolFlags;
		if (!flags.all(RE::Actor::BOOL_FLAGS::kEssential)) {
			flags.set(RE::Actor::BOOL_FLAGS::kEssential);
			madeEssential = true;
			SetBaseEssential(target.get());
		}
		auto play = [&]() { return process->SetupSpecialIdle(pc, RE::DEFAULT_OBJECT::kActionIdle, idle, false, false, target.get()); };
		ClearKillMove(pc);
		ClearKillMove(target.get());
		if (kind == Kind::kRiposte) {
			pc->NotifyAnimationGraph("blockStop");
			pc->NotifyAnimationGraph("attackStop");
			target->NotifyAnimationGraph("attackStop");
		}
		bool started = play();
		if (!started && kind == Kind::kRiposte) {
			EndGroggyAnim(target.get());
			started = play();
		}
		if (!started) {
			SKSE::log::info("[diag] rejected state: pcKillMove={} targetKillMove={} pcAttacking={} pcSneak={} dz={:.0f}",
				pc->IsInKillMove(), target->IsInKillMove(), pc->IsAttacking(), pc->IsSneaking(), victimPos.z - pcPos.z);
			pc->NotifyAnimationGraph("attackStop");
			pc->NotifyAnimationGraph("recoilStop");
			pc->NotifyAnimationGraph("staggerStop");
			target->NotifyAnimationGraph("recoilStop");
			target->NotifyAnimationGraph("staggerStop");
			auto* first = idle;
			for (auto* other : Candidates(weapon, kind)) {
				if (other == first) continue;
				idle = other;
				if ((started = play())) break;
			}
			if (!started) idle = first;
		}
		if (!started) {
			if (madeEssential) {
				flags.reset(RE::Actor::BOOL_FLAGS::kEssential);
				ClearBaseEssential();
			}
			Place(pc, oldPos, oldHeading);
			target->data.angle.z = heading;
			SKSE::log::warn("paired idle rejected ({})", idle->GetFormEditorID());
			// 일반 공격/기상 동작에서 빠져나올 시간을 두고 다시 시도
			if (g_retries < 60) {
				++g_retries;
				g_retry = 0.02f;  // 가능해지는 첫 순간에 실행
				return true;
			}
			if (kind == Kind::kRiposte) StartGroggyAnim(target.get());
			return false;
		}

		g_crit = { true, kind, target->GetHandle(), newPos, victimPos, p.heading, heading };
		g_crit.paired = true;
		Watch(g_crit.victim);
		if (Cfg().victimInvulnerable) SetInvulnerable(target.get());
		diag::Begin(pc, target.get(), idle->GetFormEditorID());
		g_motion = idle->GetFormEditorID();
		SKSE::log::info("[diag] motion: {}", idle->GetFormEditorID());
		if (Cfg().invulnerable) SetPlayerGhost(true);
		g_ghostLeft = 0;
		const int cat = Category(weapon);
		g_crit.stabAt = cat == 1 ? Cfg().stabTime2HM.value.load() : cat == 2 ? Cfg().stabTime2HW.value.load() : Cfg().stabTime.value.load();
		g_crit.madeEssential = madeEssential;
		g_crit.length = MotionLength(idle);
		g_crit.endAt = g_crit.length * Cfg().motionPercent.value / 100.0f;
		g_crit.stabAt = std::min(g_crit.stabAt, g_crit.endAt - 0.1f);  // 짧은 모션에서도 타격은 종료 전
		SKSE::log::info("[diag] retries={} length={:.2f} end={:.2f}", g_retries, g_crit.length, g_crit.endAt);
		// 처리 중에는 그로기 타이머에서 제외
		std::erase_if(g_groggy, [&](const Groggy& g) { return g.actor == g_crit.victim; });
		return true;
	}

	// [핵심] 모션 종료: 보호 해제 -> 날리기(KnockExplosion, 낮은 포물선) -> 기상 관리 목록에 등록.
	void FinishVictim(RE::PlayerCharacter* pc, RE::Actor* victim)
	{
		if (g_crit.victimReleased) return;
		g_crit.victimReleased = true;
		ClearInvulnerable();  // 넘어지는 NPC 는 무적이 아니다
		if (!victim || victim->IsDead()) return;
		SKSE::log::info("[diag] health at finish {:.1f}", Health(victim));
		if (g_crit.hitTime >= 0 && Health(victim) <= 0.0f) {
			// 모션 중에는 처치가 보류될 수 있으므로 한 번 더
			ClearKillMove(victim);
			RestoreMortality(victim);
			victim->KillImpl(pc, 0.0f, true, true);
			SKSE::log::info("[diag] lethal at finish: dead={}", victim->IsDead());
			return;
		}
		auto* process = pc->GetActorRuntimeData().currentProcess;
		const float force = g_crit.kind == Kind::kBackstab ? Cfg().backstabForce.value.load() : Cfg().launchForce.value.load();
		if (g_crit.hitTime >= 0 && g_crit.confirmed && process && force >= 0) {
			victim->NotifyAnimationGraph("PairEnd");
			ClearKillMove(victim);  // 표시가 남아 있으면 넘어짐이 늦어진다
			Recover r{ g_crit.victim };
			r.madeEssential = std::exchange(g_crit.madeEssential, false);  // 넘어지는 순간까지만 유지
			// 머리 위에서 밀어 땅에 내려 박는다
			// 공격자 쪽 살짝 위에서 밀어 바닥을 향한 낮은 포물선으로 날린다
			const auto from = pc->GetPosition();
			auto source = victim->GetPosition();
			const float d = core::Distance(XY(from), XY(source));
			const core::Vec2 away = d > 20.0f ? core::Vec2{ (source.x - from.x) / d, (source.y - from.y) / d } : core::Forward(pc->data.angle.z);
			source.x -= away.x * Cfg().slamBack.value;
			source.y -= away.y * Cfg().slamBack.value;
			source.z += Cfg().launchHeight.value;
			process->KnockExplosion(victim, source, std::max(force, 0.3f));  // 0 이면 바로 쓰러지지 않는다
			pc->NotifyAnimationGraph("PairEnd");
			g_recover.push_back(r);
		}
		g_cooldown.push_back({ g_crit.victim, Cfg().cooldown.value });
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
			                  a->GetPosition().GetDistance(pc->GetPosition()) > 250.0f || (g_crit.active && g_crit.victim == s.actor) ||
			                  std::ranges::any_of(g_groggy, [&](const Groggy& g) { return g.actor == s.actor; });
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

	// [핵심] 매 프레임: 패링 창, 그로기, 진행 중인 킬무브의 타격/종료 시점 처리.
	void Update(RE::PlayerCharacter* pc, float dt)
	{
		if (dt <= 0) return;

		if (g_moveLock > 0) {
			g_moveLock -= dt;
			if (auto* controls = RE::PlayerControls::GetSingleton()) controls->data.moveInputVec = { 0.0f, 0.0f };
		}
		g_bash = std::max(0.0f, g_bash - dt);
		if (pc->AsActorState()->GetAttackState() == RE::ATTACK_STATE_ENUM::kBash) g_bash = 0.8f;
		for (auto& b : g_blockHits) b.left -= dt;
		std::erase_if(g_blockHits, [](const Stamp& b) { return b.left <= 0; });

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
				StartGroggyAnim(a.get());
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
			// 비틀거림은 짧으므로 그로기 동안 다시 재생 (킬무브 시도 중에는 건드리지 않음)
			if (!Kneeling() && g_retry <= 0 && (g.restagger -= dt) <= 0) {
				a->NotifyAnimationGraph("attackStop");
				StartGroggyAnim(a.get());
				g.restagger = 1.2f;
			}
			return false;
		});

		UpdateRecover(dt);
		UpdateStuck(pc, dt);

		if (g_ghost && !g_crit.active && (g_ghostLeft -= dt) <= 0) {
			SetPlayerGhost(false);
			ClearAttackLeftovers(pc);
		}

		if (g_retry > 0 && (g_retry -= dt) <= 0) TryCritical(pc);

		if (!g_crit.active) return;
		g_crit.time += dt;
		// 데미지를 주기 전에 죽었다면 모션이 직접 죽인 것: 다음부터 제외
		if (auto v = g_crit.victim.get(); v && v->IsDead() && g_crit.hitTime < 0 && !g_motion.empty()) {
			SKSE::log::warn("[diag] instant death by motion {}, blocking it", g_motion);
			if (!Cfg().killDiag) {
			std::ofstream(kBlockedFile, std::ios::app) << g_motion << '\n';
			for (auto& pool : g_pool)
				std::erase_if(pool, [&](RE::TESIdleForm* f) { return g_motion == f->GetFormEditorID(); });
			}
			g_motion.clear();
			// 이미 죽었으므로 바로 정리하고 끝낸다
			RestoreMortality(v.get());
			ClearKillMove(v.get());
			ClearAttackLeftovers(pc);
			SetPlayerGhost(false);
			g_crit = {};
			return;
		}
		auto victim = g_crit.victim.get();
		if (victim && (pc->IsInKillMove() || victim->IsInKillMove())) g_crit.confirmed = true;
		if (victim && !g_crit.confirmed && g_crit.time > 0.2f) {
			SKSE::log::warn("[diag] paired motion did not play, cancelled");
			RestoreMortality(victim.get());
			SetPlayerGhost(false);
			g_crit = {};
			return;
		}
		const bool lost = !victim || !victim->Is3DLoaded() || pc->IsDead() || pc->AsActorState()->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal;
		// 위치 동기화는 엔진이 담당하므로 고정하지 않는다
		const float end = g_crit.endAt;
		const bool finishing = lost || g_crit.time >= end;
		// 블러/흔들림은 찌르는 순간, 데미지는 설정에 따라 그때 또는 모션 종료 시점
		if (!lost && !g_crit.fxDone && g_crit.time >= g_crit.stabAt) {
			g_crit.fxDone = true;
			fx::Stab(pc, victim.get());
		}
		const float damageAt = Cfg().damageAtEnd ? end : g_crit.stabAt;
		if (!lost && g_crit.hitTime < 0 && g_crit.time >= damageAt) Stab(pc, victim.get());
		if (finishing) {
			if (!lost && g_crit.confirmed && g_crit.hitTime >= 0) fx::Withdraw(pc);
			FinishVictim(pc, victim.get());
			ClearKillMove(pc);
			ClearKillMove(victim.get());
			RestoreMortality(victim.get());
			g_ghostLeft = Cfg().ghostExtra.value;  // 플레이어 모션이 끝날 때까지 유지
			g_moveLock = Cfg().playerRecovery.value;
			g_crit = {};
		}
	}

	// 방어에 성공한 쪽의 스태미나를 깎고, NPC 는 바닥나면 비틀거린다
	void DrainBlockStamina(RE::PlayerCharacter* pc, RE::Actor* victim, RE::Actor* attacker)
	{
		const auto handle = victim->GetHandle();
		if (std::ranges::any_of(g_blockHits, [&](const Stamp& b) { return b.actor == handle; })) return;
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
			if (Humanoid(attacker) && Usable(attacker)) g_parried = attacker->GetHandle();
			fx::Parry(pc, attacker);
			return;
		}
		if (attacker == pc && !g_crit.active) {
			rewards::OnMeleeHit(pc, victim, blocked);
			auto* process = pc->GetActorRuntimeData().currentProcess;
			const bool power = process && process->high && process->high->attackData &&
			                   process->high->attackData->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
			guard::OnMeleeHit(victim, !blocked && !power && !pc->IsSneaking());
			if (!blocked) fx::OnPlayerHit(pc, victim);
		}
	}

	// 패링 성공 처리, 강공격 추가 데미지, 처리 중 무적
	void ApplyPending(RE::PlayerCharacter* pc)
	{
		float health = Health(pc);
		if (auto attacker = g_parried.get()) {
			if (!pc->IsDead() && g_lastHealth > health) ChangeHealth(pc, g_lastHealth - health);
			const auto h = g_parried;
			std::erase_if(g_groggy, [&](const Groggy& g) { return g.actor == h; });
			g_groggy.push_back({ h, Cfg().groggy.value, Cfg().groggyAnimDelay.value, {}, 0, false });
			// 방어 반동이 남아 있으면 킬무브가 거부되므로 바로 푼다
			pc->NotifyAnimationGraph("recoilStop");
			pc->NotifyAnimationGraph("staggerStop");
			pc->NotifyAnimationGraph("blockStop");
			ShowGroggy(attacker.get(), Cfg().groggy.value + Cfg().groggyAnimDelay.value);
			Watch(h);
			rewards::OnParry(pc);
		}
		g_parried = {};
		health = Health(pc);
		if (g_crit.active && Cfg().invulnerable && !pc->IsDead() && health < g_critHealth)
			ChangeHealth(pc, g_critHealth - health);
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
						if (g_retry > 0 || g_moveLock > 0) {
							g_swallow = true;
						} else {
							g_retries = 0;
							g_swallow = TryCritical(pc);
						}
					}
					if (g_swallow || g_crit.active || g_retry > 0) {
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
			diag::Update(dt);
			guard::Update(self, dt);
			rewards::Update(self, dt, g_crit.active);
			if (std::exchange(g_attackPressed, false) && dt > 0 && g_retry <= 0) {
				g_retries = 0;
				TryCritical(self);
			}
			Update(self, dt);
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
			SKSE::log::info("killmove idle {}", form->GetFormEditorID());
			auto* idle = form->As<RE::TESIdleForm>();
			if (name.starts_with("pa_1hm") && name.find("sneak") != std::string::npos && name.find("back") != std::string::npos) g_sneakIdle = idle;
			// 다른 골격, 참수, 은신, 블리드아웃 전용 모션은 제외
			const char* skip[] = { "shortj", "sneak", "decap", "bleed", "bear", "dragon", "draugr", "falmer", "giant", "troll", "wolf", "saber", "sabre",
				"spider", "chaurus", "hagraven", "mammoth", "horker", "skeever", "centurion", "sphere", "spriggan", "atronach", "werewolf",
				"vamp", "ballista", "riekling", "boar", "netch", "lurker", "seeker", "benthic", "gargoyle", "horse", "mount", "dlc" };
			if (std::ranges::any_of(skip, [&](const char* x) { return name.find(x) != std::string::npos; })) continue;
			if (name.starts_with("pa_1hm")) g_pool[0].push_back(idle);
			else if (name.starts_with("pa_2hm")) g_pool[1].push_back(idle);
			else if (name.starts_with("pa_2hw")) g_pool[2].push_back(idle);
		}
		std::ifstream blockedIn(kBlockedFile);
		for (std::string line; std::getline(blockedIn, line);) {
			const auto bad = Lower(core::Trim(line).c_str());
			for (auto& pool : g_pool)
				std::erase_if(pool, [&](RE::TESIdleForm* f) { return Lower(f->GetFormEditorID()) == bad; });
		}
		for (int cat = 0; cat < 3; ++cat) {
			std::ranges::sort(g_pool[cat], {}, [](RE::TESIdleForm* f) { return Lower(f->GetFormEditorID()); });
			for (std::size_t n = 0; n < g_pool[cat].size(); ++n)
				SKSE::log::info("pool {} #{} {}", cat, n, g_pool[cat][n]->GetFormEditorID());
		}
		SKSE::log::info("sneak idle: {}, backstab idle: {}", g_sneakIdle != nullptr, g_backIdle != nullptr);
	}
}

bool IsProtected(RE::Actor* a)
{
	std::scoped_lock l(g_lock);
	const auto handle = a->GetHandle();
	if (g_crit.active && g_crit.victim == handle) return true;
	return std::ranges::any_of(g_recover, [&](const Recover& r) { return r.actor == handle; });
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
	FindIdles();
	fx::Init();
	rewards::Init();
	diag::Install();
}

void Reset()
{
	std::scoped_lock l(g_lock);
	g_crit = {};
	g_recover.clear();
	g_groggy.clear();
	g_cooldown.clear();
	g_blockTime = g_whiff = g_retry = 0;
	fx::Reset();
	ClearInvulnerable();
	ClearBaseEssential();
	rewards::Reset();
	guard::Reset();
	SetPlayerGhost(false);
	g_swallow = false;
	g_wasBlocking = g_windowOpen = g_attackPressed = false;
	g_lastHealth = g_critHealth = 0;
	g_parried = {};
	g_bash = g_moveLock = 0;
	g_blockHits.clear();
	g_affected.clear();
}

// 저장 직전에 호출. 액터에 남긴 플래그를 모두 되돌려 세이브에 남지 않게 한다.
void ReleaseAll()
{
	std::scoped_lock l(g_lock);
	for (auto& g : g_groggy)
		if (g.started) EndGroggyAnim(g.actor.get().get());
	g_groggy.clear();
	fx::Reset();
	ClearInvulnerable();
	ClearBaseEssential();
	rewards::Reset();
	guard::Reset();
	SetPlayerGhost(false);
	for (auto& r : g_recover) EndRecover(r);
	g_recover.clear();
	RestoreMortality(g_crit.victim.get().get());
	if (g_crit.active && g_crit.kind == Kind::kRiposte && !g_crit.victimReleased) EndGroggyAnim(g_crit.victim.get().get());
	g_crit = {};
}
}
