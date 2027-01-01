// INI 읽기/쓰기.
#include "PCH.h"
#include "Settings.h"
#include "Core.h"

namespace {
	const std::filesystem::path kPath = "Data/SKSE/Plugins/HMPCombat.ini";
}

Settings& Settings::Get()
{
	static Settings s;
	return s;
}

void Settings::Reset()
{
	ForEachFloat([](Float& v) { v.value = v.def; });
	ForEachBool([](Bool& v) { v.value = v.def; });
}

void Settings::Load()
{
	Reset();
	std::ifstream in(kPath);
	if (!in) {
		SKSE::log::warn("INI not found, writing defaults");
		Save();
		return;
	}
	std::map<std::string, std::string> kv;
	for (std::string line; std::getline(in, line);) {
		line = core::Trim(line.substr(0, line.find(';')));
		const auto eq = line.find('=');
		if (eq != std::string::npos) kv[core::Trim(line.substr(0, eq))] = core::Trim(line.substr(eq + 1));
	}
	ForEachFloat([&](Float& v) {
		if (auto it = kv.find(v.key); it != kv.end()) {
			float out{};
			const auto& s = it->second;
			// from_chars: 로케일 영향 없음, 예외 없음
			if (std::from_chars(s.data(), s.data() + s.size(), out).ec == std::errc{} && std::isfinite(out))
				v.value = std::clamp(out, v.min, v.max);
		}
	});
	ForEachBool([&](Bool& v) {
		if (auto it = kv.find(v.key); it != kv.end()) v.value = it->second == "true" || it->second == "1";
	});
}

bool Settings::Save()
{
	auto tmp = kPath;
	tmp += ".tmp";
	{
		std::ofstream out(tmp, std::ios::trunc);
		if (!out) return false;
		std::string section;
		auto head = [&](const char* s) {
			if (section != s) out << '[' << (section = s) << "]\n";
		};
		ForEachBool([&](Bool& v) { head(v.section); out << v.key << '=' << (v.value ? "true" : "false") << '\n'; });
		ForEachFloat([&](Float& v) { head(v.section); out << v.key << '=' << std::format("{:.2f}", v.value.load()) << '\n'; });
		if (!out.good()) return false;
	}
	std::error_code ec;
	std::filesystem::rename(tmp, kPath, ec);
	return !ec;
}
