#include "../src/Core.h"
#include <cassert>
#include <cstdio>
using namespace core;
int main()
{
	// 모든 방향에서: 정렬 결과가 정확한 거리/원뿔/마주봄을 만족
	for (int deg = 0; deg < 360; ++deg) {
		const float h = deg * kPi / 180.0f;
		const Vec2 v{ 1234.f, -567.f };
		for (bool behind : { true, false }) {
			const auto p = Align(v, h, 80.f, behind);
			assert(std::fabs(Distance(v, p.pos) - 80.f) < 0.01f);
			assert(InCone(v, h, p.pos, 10.f, behind));
			assert(!InCone(v, h, p.pos, 10.f, !behind));
			assert(InCone(p.pos, p.heading, v, 10.f, false));  // 공격자는 항상 대상을 정면으로
		}
	}
	assert(ExtraDamage(20.f, 5.f) == 80.f);
	assert(ExtraDamage(-20.f, 3.f) == 40.f);
	assert(ExtraDamage(20.f, 0.5f) == 0.f);
	assert(Trim("  a b \r\n") == "a b" && Trim("   ").empty());
	std::puts("core tests passed");
}
