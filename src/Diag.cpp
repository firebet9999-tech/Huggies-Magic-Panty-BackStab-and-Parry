#include "PCH.h"
#include "Diag.h"
#include "Guard.h"
#include "Settings.h"

#include <atomic>

extern "C" __declspec(dllimport) unsigned short __stdcall RtlCaptureStackBackTrace(unsigned long, unsigned long, void**, unsigned long*);

namespace diag {
namespace {
	std::atomic<RE::FormID> g_victim{ 0 };
	std::atomic<float> g_time{ 0 };
	RE::ActorHandle g_handle, g_player;
	float g_health = 0;
	int g_state = -1;
	bool g_dead = false;

	// 호출 경로를 SkyrimSE.exe 기준 오프셋으로 기록
	std::string Stack()
	{
		void* frames[24]{};
		const auto count = RtlCaptureStackBackTrace(1, 24, frames, nullptr);
		const auto base = REL::Module::get().base();
		std::string out;
		for (unsigned short i = 0; i < count; ++i) {
			const auto address = reinterpret_cast<std::uintptr_t>(frames[i]);
			if (address >= base && address - base < 0x4000000)
				out += std::format("exe+{:X} ", address - base);
			else
				out += std::format("ext:{:X} ", address);
		}
		return out;
	}

	// [핵심] Actor::KillImpl(vtable 0x10E). 킬무브는 시작 0.4초에 데미지 0 으로 이 함수를 직접 불러 즉사시킨다.
	// 파일 이름은 진단용이지만 즉사 차단이 여기 있으므로 지우지 말 것.
	struct KillHook {
		static void thunk(RE::Actor* self, RE::Actor* attacker, float damage, bool sendEvent, bool ragdoll)
		{
			if (self && self->GetFormID() == g_victim.load()) {
				SKSE::log::info("[kill] KillImpl t={:.3f} damage={:.1f} attacker={:08X} sendEvent={} ragdoll={}", g_time.load(), damage,
					attacker ? attacker->GetFormID() : 0, sendEvent, ragdoll);
				SKSE::log::info("[kill] callers: {}", Stack());
			}
			if (guard::BlockKill(self, attacker)) return;
			original(self, attacker, damage, sendEvent, ragdoll);
		}
		static inline REL::Relocation<decltype(thunk)> original;
	};

	struct AnimSink : RE::BSTEventSink<RE::BSAnimationGraphEvent> {
		RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* e, RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
		{
			if (e && e->holder && g_victim.load() != 0)
				SKSE::log::info("[kill] anim t={:.3f} {} '{}' '{}'", g_time.load(), e->holder->GetFormID() == 0x14 ? "PC " : "NPC",
					e->tag.c_str(), e->payload.c_str());
			return RE::BSEventNotifyControl::kContinue;
		}
	} g_anim;

	struct DeathSink : RE::BSTEventSink<RE::TESDeathEvent> {
		RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* e, RE::BSTEventSource<RE::TESDeathEvent>*) override
		{
			if (e && e->actorDying && e->actorDying->GetFormID() == g_victim.load())
				SKSE::log::info("[kill] death event t={:.3f} dead={} killer={:08X}", g_time.load(), e->dead,
					e->actorKiller ? e->actorKiller->GetFormID() : 0);
			return RE::BSEventNotifyControl::kContinue;
		}
	} g_death;

	void End()
	{
		if (auto a = g_handle.get()) a->RemoveAnimationGraphEventSink(&g_anim);
		if (auto a = g_player.get()) a->RemoveAnimationGraphEventSink(&g_anim);
		g_victim = 0;
	}
}

void Install()
{
	REL::Relocation<std::uintptr_t> character{ RE::VTABLE_Character[0] };
	if (Settings::Get().hookKill) KillHook::original = character.write_vfunc(0x10E, KillHook::thunk);
	if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) holder->AddEventSink<RE::TESDeathEvent>(&g_death);
}

void Begin(RE::Actor* pc, RE::Actor* victim, const char* motion)
{
	if (!Settings::Get().killDiag) return;
	End();
	g_handle = victim->GetHandle();
	g_player = pc->GetHandle();
	g_time = 0;
	g_health = 0;
	g_state = -1;
	g_dead = false;
	g_victim = victim->GetFormID();
	victim->AddAnimationGraphEventSink(&g_anim);
	pc->AddAnimationGraphEventSink(&g_anim);
	SKSE::log::info("[kill] ===== begin motion={} victim={:08X} =====", motion ? motion : "?", victim->GetFormID());
}

// 체력/생존 상태가 바뀌는 프레임을 기록, 6초 뒤 종료
void Update(float dt)
{
	if (g_victim.load() == 0 || dt <= 0) return;
	g_time = g_time.load() + dt;
	auto a = g_handle.get();
	if (!a || g_time.load() > 6.0f) {
		SKSE::log::info("[kill] ===== end =====");
		End();
		return;
	}
	const float health = a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth);
	const int state = static_cast<int>(a->AsActorState()->GetLifeState());
	const bool dead = a->IsDead();
	if (std::fabs(health - g_health) > 0.5f || state != g_state || dead != g_dead) {
		SKSE::log::info("[kill] state t={:.3f} health={:.1f} lifeState={} dead={} killMove={}", g_time.load(), health, state, dead,
			a->IsInKillMove());
		g_health = health;
		g_state = state;
		g_dead = dead;
	}
}
}
