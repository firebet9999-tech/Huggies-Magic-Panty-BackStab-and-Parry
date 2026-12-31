#pragma once
// 즉사 원인 추적: 기록만 하고 게임 동작은 바꾸지 않는다
namespace diag {
	void Install();
	void Begin(RE::Actor* pc, RE::Actor* victim, const char* motion);
	void Update(float dt);\n\tvoid EndProtection();
}
