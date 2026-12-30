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

	bool IsHitSection(const Settings::Float& v) { return std::string_view(v.section) == "HitEffects"; }

	void __stdcall Render()
	{
		auto& s = Settings::Get();
		Buttons();
		s.ForEachBool([](Settings::Bool& v) {
			bool b = v.value;
			if (ImGuiMCP::Checkbox(v.label, &b)) v.value = b;
		});
		s.ForEachFloat([](Settings::Float& v) {
			if (!IsHitSection(v)) Slider(v);
		});
		if (ImGuiMCP::Button("블러 미리보기 (메뉴를 닫으면 재생)")) s.testBlur = true;
	}

	void __stdcall RenderHit()
	{
		auto& s = Settings::Get();
		Buttons();
		s.ForEachFloat([](Settings::Float& v) {
			if (IsHitSection(v)) Slider(v);
		});
	}
}

void Register()
{
	if (!SKSEMenuFramework::IsInstalled()) {
		SKSE::log::warn("[diag] menu: SKSEMenuFramework.dll not found");
		return;
	}
	SKSEMenuFramework::SetSection("HMP Combat");
	SKSEMenuFramework::AddSectionItem("설정", Render);
	SKSEMenuFramework::AddSectionItem("타격감", RenderHit);
	SKSE::log::info("[diag] menu registered (module loaded={})", GetModuleHandleW(L"SKSEMenuFramework") != nullptr);
}
}
