// SKSE Menu Framework 메뉴. 항목은 Page() 의 키 이름 규칙으로 분류.
#include "PCH.h"
#include "Menu.h"
#include "Settings.h"
#include "SKSEMenuFramework.h"

namespace menu {
namespace {
	void Slider(Settings::Float& v)
	{
		float f = v.value;
		const bool integer = v.key[0] == 'i';
		if (ImGuiMCP::SliderFloat(v.label, &f, v.min, v.max, integer ? "%.0f" : "%.2f"))
			v.value = std::clamp(integer ? std::round(f) : f, v.min, v.max);
	}

	void Buttons()
	{
		auto& s = Settings::Get();
		if (ImGuiMCP::Button("INI에 저장") && !s.Save()) SKSE::log::error("INI save failed");
		ImGuiMCP::SameLine();
		if (ImGuiMCP::Button("INI 다시 읽기")) s.Load();
		ImGuiMCP::SameLine();
		if (ImGuiMCP::Button("기본값")) s.Reset();
	}

	// 항목 키로 메뉴 페이지를 정한다
	int Page(std::string_view key, std::string_view section)
	{
		auto has = [&](std::initializer_list<std::string_view> words) {
			return std::ranges::any_of(words, [&](std::string_view w) { return key.find(w) != std::string_view::npos; });
		};
		if (section == "HitEffects" || has({ "HitStop", "bHitEffects" })) return 5;
		if (has({ "Heal", "Stamina", "Magicka", "bMissDrain", "bShieldReflect" })) return 3;
		if (has({ "Parry", "Whiff", "Groggy", "bParry" })) return 1;
		if (has({ "Mult", "Damage", "Difficulty", "Armor", "MaxNormalHit" }) && !has({ "Invulner" })) return 2;
		if (has({ "Blur", "Shake", "KillChance" })) return 4;
		if (has({ "Debug", "Diagnostics", "bHook" })) return 6;
		return 0;
	}

	void DrawPage(int page)
	{
		auto& s = Settings::Get();
		Buttons();
		s.ForEachBool([&](Settings::Bool& v) {
			if (Page(v.key, v.section) != page) return;
			bool b = v.value;
			if (ImGuiMCP::Checkbox(v.label, &b)) v.value = b;
		});
		s.ForEachFloat([&](Settings::Float& v) {
			if (Page(v.key, v.section) == page) Slider(v);
		});
		if (page == 4 && ImGuiMCP::Button("블러 미리보기 (메뉴를 닫으면 재생)")) s.testBlur = true;
	}

	void __stdcall RenderCritical() { DrawPage(0); }
	void __stdcall RenderParry() { DrawPage(1); }
	void __stdcall RenderDamage() { DrawPage(2); }
	void __stdcall RenderReward() { DrawPage(3); }
	void __stdcall RenderEffects() { DrawPage(4); }
	void __stdcall RenderHit() { DrawPage(5); }
	void __stdcall RenderDebug() { DrawPage(6); }
}

void Register()
{
	if (!SKSEMenuFramework::IsInstalled()) {
		SKSE::log::warn("[diag] menu: SKSEMenuFramework.dll not found");
		return;
	}
	SKSEMenuFramework::SetSection("HMP Combat");
	SKSEMenuFramework::AddSectionItem("1. 뒤잡·앞잡", RenderCritical);
	SKSEMenuFramework::AddSectionItem("2. 패링·그로기", RenderParry);
	SKSEMenuFramework::AddSectionItem("3. 데미지", RenderDamage);
	SKSEMenuFramework::AddSectionItem("4. 체력·스태미나·반사", RenderReward);
	SKSEMenuFramework::AddSectionItem("5. 화면·음향", RenderEffects);
	SKSEMenuFramework::AddSectionItem("6. 타격감", RenderHit);
	SKSEMenuFramework::AddSectionItem("7. 진단", RenderDebug);
	SKSE::log::info("[diag] menu registered (module loaded={})", GetModuleHandleW(L"SKSEMenuFramework") != nullptr);
}
}
