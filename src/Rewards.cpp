#include "PCH.h"
#include "Rewards.h"
#include "Settings.h"

namespace rewards {
namespace {
	RE::TESEffectShader* g_vampire = nullptr;

	// 휘두름 추적 (헛스윙 판정)
	bool g_swing = false, g_power = false, g_hit = false;
	float g_afterSwing = 0;
	// 반사
	float g_blockAge = 10.0f, g_reflectCooldown = 0, g_health = 0, g_refundFrom = 0;
	// 일반 공격 피해 진단
	struct Seen { RE::ActorHandle actor; float health; };
	std::vector<Seen> g_seen;
	Seen g_check{};

	Settings& Cfg() { return Settings::Get(); }

	float Value(RE::Actor* a, RE::ActorValue av) { return a->AsActorValueOwner()->GetActorValue(av); }

	// ActorValueOwner vtable 06: (modifier=damage, actorValue, value)
	void Change(RE::Actor* a, RE::ActorValue av, float delta)
	{
		if (!a || delta == 0.0f) return;
		auto* owner = a->AsActorValueOwner();
		auto* vtbl = *reinterpret_cast<std::uintptr_t**>(owner);
		using Fn = void (*)(RE::ActorValueOwner*, std::uint32_t, RE::ActorValue, float);
		reinterpret_cast<Fn>(vtbl[0x06])(owner, 2u, av, delta);
	}

	RE::TESEffectShader* MakeShader(RE::TESEffectShader* source, std::uint8_t r, std::uint8_t g, std::uint8_t b)
	{
		auto* factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESEffectShader>();
		auto* shader = factory ? factory->Create() : nullptr;
		if (!shader) return nullptr;
		shader->data = source->data;
		shader->fillTexture.textureName = source->fillTexture.textureName;
		shader->membranePaletteTexture.textureName = source->membranePaletteTexture.textureName;
		const RE::Color color{ r, g, b, 255 };
		shader->data.fillTextureEffectColorKey1 = color;
		shader->data.fillTextureEffectColorKey2 = color;
		shader->data.fillTextureEffectColorKey3 = color;
		shader->data.edgeEffectColor = color;
		shader->data.fillTextureEffectPersistentAlphaRatio = 0.2f;  // 미약하게
		shader->data.edgeEffectPersistentAlphaRatio = 0.35f;
		return shader;
	}

	void Glow(RE::Actor* a, RE::TESEffectShader* shader)
	{
		if (Cfg().rewardEffect && shader) a->ApplyEffectShader(shader, 0.6f);
	}

	void Heal(RE::PlayerCharacter* pc, float flat, float percent, bool showEffect)
	{
		if (pc->IsDead()) return;
		const float amount = flat + pc->AsActorValueOwner()->GetPermanentActorValue(RE::ActorValue::kHealth) * percent / 100.0f;
		if (amount <= 0) return;
		Change(pc, RE::ActorValue::kHealth, amount);
		if (showEffect) Glow(pc, g_vampire);
	}

	bool PowerAttacking(RE::PlayerCharacter* pc)
	{
		auto* process = pc->GetActorRuntimeData().currentProcess;
		auto* high = process ? process->high : nullptr;
		return high && high->attackData && high->attackData->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack);
	}

	bool MeleeEquipped(RE::PlayerCharacter* pc)
	{
		auto* obj = pc->GetEquippedObject(false);
		auto* w = obj ? obj->As<RE::TESObjectWEAP>() : nullptr;
		return !w || !(w->IsBow() || w->IsCrossbow() || w->IsStaff());
	}

	void TrackSwing(RE::PlayerCharacter* pc, float dt, bool critical)
	{
		const auto state = pc->AsActorState()->GetAttackState();
		const bool swinging = state == RE::ATTACK_STATE_ENUM::kSwing || state == RE::ATTACK_STATE_ENUM::kHit;
		if (critical) {
			g_swing = false;
			g_afterSwing = 0;
			return;
		}
		if (swinging) {
			if (!g_swing) {
				g_swing = true;
				g_hit = false;
				g_power = PowerAttacking(pc);
			}
			g_afterSwing = 0.1f;  // 타격 이벤트가 늦게 올 수 있어 잠시 기다림
		} else if (g_swing && (g_afterSwing -= dt) <= 0) {
			g_swing = false;
			if (!g_hit && Cfg().missDrain && MeleeEquipped(pc))
				Change(pc, RE::ActorValue::kStamina, -(g_power ? Cfg().missPower.value.load() : Cfg().missLight.value.load()));
		}
	}

	// 일반 타격으로 체력이 얼마나 줄었는지 기록 (비정상 데미지 확인용)
	void TrackDamage(RE::PlayerCharacter* pc)
	{
		if (auto a = g_check.actor.get()) {
			SKSE::log::info("[diag] normal hit: health {:.1f} -> {:.1f} pcKillMove={}", g_check.health, Value(a.get(), RE::ActorValue::kHealth),
				pc->IsInKillMove());
			g_check = {};
		}
		g_seen.clear();
		auto* lists = RE::ProcessLists::GetSingleton();
		if (!lists) return;
		for (auto& handle : lists->highActorHandles) {
			auto a = handle.get();
			if (a && a.get() != pc && a->GetPosition().GetDistance(pc->GetPosition()) < 400.0f)
				g_seen.push_back({ handle, Value(a.get(), RE::ActorValue::kHealth) });
		}
	}
}

void Init()
{
	// Vampiric Drain의 효과 셰이더를 우선 복제한다. 셰이더가 없는 환경에서는
	// Oakflesh 셰이더를 사용하되 흡혈 느낌의 진홍-자주색으로 틴트한다.
	g_vampire = nullptr;
	auto* vampiricDrain = RE::TESForm::LookupByID<RE::SpellItem>(0x000B8780);
	auto* effect = vampiricDrain && !vampiricDrain->effects.empty() && vampiricDrain->effects[0] ? vampiricDrain->effects[0]->baseEffect : nullptr;
	auto* source = effect ? (effect->data.effectShader ? effect->data.effectShader : effect->data.enchantShader) : nullptr;
	if (!source) {
		auto* fallbackSpell = RE::TESForm::LookupByID<RE::SpellItem>(0x0005AD5C);
		auto* fallbackEffect = fallbackSpell && !fallbackSpell->effects.empty() && fallbackSpell->effects[0] ? fallbackSpell->effects[0]->baseEffect : nullptr;
		source = fallbackEffect ? (fallbackEffect->data.effectShader ? fallbackEffect->data.effectShader : fallbackEffect->data.enchantShader) : nullptr;
	}
	if (source) g_vampire = MakeShader(source, 125, 18, 75);
	SKSE::log::info("[diag] vampiric reward shader: {} (drain source={})", g_vampire != nullptr, effect != nullptr);
}

void Reset()
{
	g_swing = g_power = g_hit = false;
	g_afterSwing = g_reflectCooldown = g_health = g_refundFrom = 0;
	g_blockAge = 10.0f;
	g_seen.clear();
	g_check = {};
}

void Update(RE::PlayerCharacter* pc, float dt, bool critical)
{
	if (dt <= 0) return;
	if (g_refundFrom > 0) {
		const float now = Value(pc, RE::ActorValue::kHealth);
		if (!pc->IsDead() && g_refundFrom > now) Change(pc, RE::ActorValue::kHealth, g_refundFrom - now);
		g_refundFrom = 0;
	}
	g_blockAge = pc->IsBlocking() ? 0.0f : g_blockAge + dt;
	g_reflectCooldown = std::max(0.0f, g_reflectCooldown - dt);
	TrackSwing(pc, dt, critical);
	TrackDamage(pc);
	g_health = Value(pc, RE::ActorValue::kHealth);
}

void OnMeleeHit(RE::PlayerCharacter* pc, RE::Actor* victim, bool blocked)
{
	const bool first = !g_hit;
	g_hit = true;
	const auto handle = victim->GetHandle();
	for (auto& s : g_seen)
		if (s.actor == handle) g_check = s;
	// 약공격이 실제로 들어갔을 때만, 휘두름 한 번에 한 번
	if (first && !blocked && !PowerAttacking(pc) && Cfg().hitStamina.value > 0) {
		Change(pc, RE::ActorValue::kStamina, Cfg().hitStamina.value);
		Glow(pc, g_vampire);
	}
}

void OnParry(RE::PlayerCharacter* pc) { Heal(pc, Cfg().parryHeal.value, Cfg().parryHealPct.value, true); }
void OnCritical(RE::PlayerCharacter* pc) { Heal(pc, Cfg().critHeal.value, Cfg().critHealPct.value, true); }

void OnProjectile(RE::PlayerCharacter* pc, RE::Actor* shooter, RE::FormID source)
{
	if (!Cfg().reflect || g_blockAge > 0.25f || g_reflectCooldown > 0) return;
	auto* left = pc->GetEquippedObject(true);
	auto* shield = left ? left->As<RE::TESObjectARMO>() : nullptr;
	if (!shield || !shield->IsShield()) return;

	const auto from = pc->GetPosition(), to = shooter->GetPosition();
	const float dx = to.x - from.x, dy = to.y - from.y;
	float diff = std::fabs(std::atan2(dx, dy) - pc->data.angle.z);
	if (diff > 3.14159f) diff = 6.28319f - diff;
	if (diff > 1.4f) return;  // 방패 정면에서 온 것만

	const float magicka = Cfg().reflectMagicka.value, stamina = Cfg().reflectStamina.value;
	if (Value(pc, RE::ActorValue::kMagicka) < magicka || Value(pc, RE::ActorValue::kStamina) < stamina) return;

	const RE::NiPoint3 origin{ from.x + std::sin(pc->data.angle.z) * 50.0f, from.y + std::cos(pc->data.angle.z) * 50.0f, from.z + 100.0f };
	const float ox = to.x - origin.x, oy = to.y - origin.y, oz = to.z + 80.0f - origin.z;
	const RE::Projectile::ProjectileRot angles{ -std::atan2(oz, std::hypot(ox, oy)), std::atan2(ox, oy) };
	RE::ProjectileHandle handle;

	auto* form = RE::TESForm::LookupByID(source);
	if (auto* spell = form ? form->As<RE::SpellItem>() : nullptr) {
		if (spell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration) return;  // 화염 분사형은 제외
		RE::Projectile::LaunchSpell(&handle, pc, spell, origin, angles);
	} else {
		auto* weapon = form ? form->As<RE::TESObjectWEAP>() : nullptr;
		auto* ammo = shooter->GetCurrentAmmo();
		if (!weapon || !ammo || !(weapon->IsBow() || weapon->IsCrossbow())) return;
		RE::Projectile::LaunchArrow(&handle, pc, ammo, weapon, origin, angles);
	}
	Change(pc, RE::ActorValue::kMagicka, -magicka);
	Change(pc, RE::ActorValue::kStamina, -stamina);
	g_refundFrom = g_health;  // 반사에 성공하면 받은 체력 피해를 되돌림
	g_reflectCooldown = 0.3f;
	SKSE::log::info("[diag] reflected {:08X}", source);
}
}
