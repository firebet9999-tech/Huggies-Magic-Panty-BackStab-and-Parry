#include "PCH.h"
#include "Menu.h"
#include "Settings.h"
#include "SKSEMenuFramework.h"

namespace menu {
namespace {
	void __stdcall Render()
	{
		auto& s = Settings::Get();
		s.ForEachBool([](Settings::Bool& v) {
			bool b = v.value;
			if (ImGuiMCP::Checkbox(v.label, &b)) v.value = b;
		});
		s.ForEachFloat([](Settings::Float& v) {
			float f = v.value;
			// Ctrl+클릭 직접 입력도 범위 안으로 제한
			if (ImGuiMCP::SliderFloat(v.label, &f, v.min, v.max, "%.2f")) v.value = std::clamp(f, v.min, v.max);
		});
		if (ImGuiMCP::Button("Save to INI") && !s.Save()) SKSE::log::error("INI save failed");
		ImGuiMCP::SameLine();
		if (ImGuiMCP::Button("Reload INI")) s.Load();
		ImGuiMCP::SameLine();
		if (ImGuiMCP::Button("Defaults")) s.Reset();
	}
}

void Register()
{
	if (!SKSEMenuFramework::IsInstalled()) return;
	// 헤더는 DLL 로드 시점에 핸들을 캐시하므로(로드 순서에 따라 null) 여기서 다시 얻는다
	menuFramework = GetModuleHandle(L"SKSEMenuFramework");
	if (!menuFramework) return;
	SKSEMenuFramework::SetSection("Backstab & Riposte");
	SKSEMenuFramework::AddSectionItem("Settings", Render);
}
}
