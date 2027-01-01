// 비정상 피해 보호와 즉사 차단.
#include "PCH.h"
#include "Guard.h"
#include "Combat.h"
#include "Settings.h"

namespace guard {
namespace {
	struct Track {
		RE::ActorHandle actor;
		RE::FormID id;
		float health;       // 직전 프레임 체력
		float hit = 0;      // 플레이어에게 맞은 뒤 남은 검사 시간
		bool reference = false;
		float allow = 0;    // 검사 제외 시간
	};
	std::recursive_mutex g_lock;
	std::vector<Track> g_tracks;
	// 대상별 직전 정상 타격: (피해량, 무기). 방어도가 다른 대상의 값을 섞지 않는다
	std::map<RE::FormID, std::pair<float, RE::FormID>> g_sane;

	RE::FormID WeaponID()
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* obj = pc ? pc->GetEquippedObject(false) : nullptr;
		return obj ? obj->GetFormID() : 0;
	}

	// 게임의 데미지 계산식이 말하는 이번 타격의 크기
	float Estimate(RE::Actor* victim)
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		RE::HitData hit{};
		hit.Populate(pc, victim, pc->GetEquippedEntryData(false));
		return std::fabs(hit.totalDamage);
	}

	float Health(RE::Actor* a) { return a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth); }

	void SetHealth(RE::Actor* a, float target)
	{
		auto* owner = a->AsActorValueOwner();
		auto* vtbl = *reinterpret_cast<std::uintptr_t**>(owner);
		using Fn = void (*)(RE::ActorValueOwner*, std::uint32_t, RE::ActorValue, float);
		reinterpret_cast<Fn>(vtbl[0x06])(owner, 2u, RE::ActorValue::kHealth, target - Health(a));
	}

	float WeaponDamage()
	{
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* obj = pc ? pc->GetEquippedObject(false) : nullptr;
		auto* weapon = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
		return weapon ? std::max(1.0f, static_cast<float>(weapon->GetAttackDamage())) : 10.0f;
	}

	// 절대 상한을 넘거나, 최대 체력의 10% 이상이면서 계산값의 4배를 넘으면 비정상
	bool Abnormal(RE::Actor* victim, float drop)
	{
		if (drop > std::max(Settings::Get().maxNormalHit.value.load(), WeaponDamage() * 30.0f)) return true;
		auto* pc = RE::PlayerCharacter::GetSingleton();
		if (pc->IsSneaking()) return false;  // 은신 공격 배수는 허용
		const float max = victim->AsActorValueOwner()->GetPermanentActorValue(RE::ActorValue::kHealth);
		if (max <= 0 || drop < max * 0.1f) return false;
		const float estimate = Estimate(victim);
		return estimate > 0 && drop > estimate * 4.0f;
	}

	Track* Find(RE::FormID id)
	{
		for (auto& t : g_tracks)
			if (t.id == id) return &t;
		return nullptr;
	}

	void Correct(RE::Actor* a, Track& t, const char* how)
	{
		const float now = Health(a);
		const float estimate = Estimate(a);
		const float replacement = estimate > 0 ? estimate : WeaponDamage();
		auto* pc = RE::PlayerCharacter::GetSingleton();
		auto* process = pc->GetActorRuntimeData().currentProcess;
		auto* high = process ? process->high : nullptr;
		SKSE::log::warn("[guard] abnormal damage ({}): {:.1f} -> {:.1f}, replaced with {:.1f}; pcKillMove={} targetKillMove={} attackMult={:.2f}",
			how, t.health, now, replacement, pc->IsInKillMove(), a->IsInKillMove(),
			high && high->attackData ? high->attackData->data.damageMult : -1.0f);
		SetHealth(a, t.health - replacement);
	}
}

void Reset()
{
	std::scoped_lock l(g_lock);
	g_tracks.clear();
	g_sane.clear();
}

void Allow(RE::Actor* victim)
{
	std::scoped_lock l(g_lock);
	if (auto* t = Find(victim->GetFormID())) t->allow = 1.0f;
}

void OnMeleeHit(RE::Actor* victim, bool reference)
{
	std::scoped_lock l(g_lock);
	if (auto* t = Find(victim->GetFormID())) {
		t->hit = 0.2f;
		t->reference = reference;
	}
}

float ReferenceDamage(RE::Actor* victim)
{
	std::scoped_lock l(g_lock);
	const auto it = g_sane.find(victim->GetFormID());
	return it != g_sane.end() && it->second.second == WeaponID() ? it->second.first : 0.0f;
}

// KillImpl 훅이 호출. 보호 중이고 체력이 남은 대상의 처치를 막는다.
bool BlockKill(RE::Actor* victim, RE::Actor* attacker)
{
	if (!victim) return false;
	// 1) 뒤잡/앞잡 대상은 체력이 남아 있는 한 게임이 직접 죽이지 못한다
	if (combat::IsProtected(victim) && Health(victim) > 0.0f) {
		SKSE::log::info("[guard] blocked scripted kill on {:08X}", victim->GetFormID());
		return true;
	}
	// 2) 일반 타격 한 번에 비정상적으로 큰 피해로 죽는 경우
	if (!Settings::Get().damageGuard || !attacker || attacker != RE::PlayerCharacter::GetSingleton() || combat::IsProtected(victim)) return false;
	std::scoped_lock l(g_lock);
	auto* t = Find(victim->GetFormID());
	if (!t || t->allow > 0) return false;
	// 정상 피해였어도 죽었을 상황은 막지 않는다
	if (!Abnormal(victim, t->health - Health(victim)) || t->health <= Estimate(victim)) return false;
	Correct(victim, *t, "lethal");
	return true;
}

void Update(RE::PlayerCharacter* pc, float dt)
{
	if (dt <= 0) return;
	std::scoped_lock l(g_lock);
	for (auto& t : g_tracks) {
		if (t.hit <= 0 || t.allow > 0) continue;
		auto a = t.actor.get();
		if (!a || a->IsDead()) continue;
		const float drop = t.health - Health(a.get());
		if (drop <= 0.5f) continue;
		if (Settings::Get().damageGuard && Abnormal(a.get(), drop))
			Correct(a.get(), t, "hit");
		else if (t.reference && drop >= 0.1f) {
			g_sane[t.id] = { drop, WeaponID() };
		}
		t.hit = 0;
	}
	std::vector<Track> next;
	if (auto* lists = RE::ProcessLists::GetSingleton()) {
		for (auto& handle : lists->highActorHandles) {
			auto a = handle.get();
			if (!a || a.get() == pc || a->GetPosition().GetDistance(pc->GetPosition()) > 600.0f) continue;
			Track t{ handle, a->GetFormID(), Health(a.get()) };
			if (auto* old = Find(t.id)) {
				t.hit = std::max(0.0f, old->hit - dt);
				t.reference = old->reference;
				t.allow = std::max(0.0f, old->allow - dt);
			}
			next.push_back(t);
		}
	}
	g_tracks = std::move(next);
}
}
