#pragma once
// 게임 API에 의존하지 않는 순수 로직 (tests/core_test.cpp 로 검증)
#include <algorithm>
#include <cmath>
#include <string>

namespace core {
	inline constexpr float kPi = 3.14159265358979f;
	struct Vec2 { float x, y; };

	// 스카이림 heading: 0 = +Y, 시계방향 증가
	inline Vec2 Forward(float heading) { return { std::sin(heading), std::cos(heading) }; }

	inline float Distance(Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

	// observer 가 정면(behind=false) 또는 등 뒤(behind=true) 원뿔 안에 other 가 있는지
	inline bool InCone(Vec2 observer, float heading, Vec2 other, float coneDegrees, bool behind)
	{
		const float len = Distance(observer, other);
		if (len < 1.0f) return false;
		const Vec2 f = Forward(heading);
		float dot = (f.x * (other.x - observer.x) + f.y * (other.y - observer.y)) / len;
		if (behind) dot = -dot;
		return dot >= std::cos(coneDegrees * 0.5f * kPi / 180.0f);
	}

	// 공격자를 피해자 기준 정확한 위치/방향에 맞춘다
	struct Placement { Vec2 pos; float heading; };
	inline Placement Align(Vec2 victim, float victimHeading, float distance, bool fromBehind)
	{
		const Vec2 f = Forward(victimHeading);
		const float s = fromBehind ? -distance : distance;
		float h = fromBehind ? victimHeading : victimHeading + kPi;
		h = std::fmod(h, 2.0f * kPi);
		if (h < 0) h += 2.0f * kPi;
		return { { victim.x + f.x * s, victim.y + f.y * s }, h };
	}

	// 엔진이 이미 1배를 적용했으므로 추가로 깎을 양
	inline float ExtraDamage(float dealt, float mult) { return std::fabs(dealt) * std::max(0.0f, mult - 1.0f); }

	inline std::string Trim(const std::string& s)
	{
		const auto a = s.find_first_not_of(" \t\r\n");
		if (a == std::string::npos) return {};
		return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
	}
}
