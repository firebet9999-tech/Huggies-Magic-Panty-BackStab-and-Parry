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
			const bool integer = v.key[0] == 'i';
			if (ImGuiMCP::SliderFloat(v.label, &f, v.min, v.max, integer ? "%.0f" : "%.2f"))
				v.value = std::clamp(integer ? std::round(f) : f, v.min, v.max);
		});
		if (ImGuiMCP::Button("INI에 저장") && !s.Save()) SKSE::log::error("INI save failed");
		ImGuiMCP::SameLine();
		if (ImGuiMCP::Button("INI 다시 읽기")) s.Load();
		ImGuiMCP::SameLine();
		if (ImGuiMCP::Button("기본값")) s.Reset();
	}
}

void Register()
{
	if (!SKSEMenuFramework::IsInstalled()) return;
	SKSEMenuFramework::SetSection("HMP Combat");
	SKSEMenuFramework::AddSectionItem("설정", Render);
}
}
