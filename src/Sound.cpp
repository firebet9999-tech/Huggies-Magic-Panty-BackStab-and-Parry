// WAV 재생기. Windows waveOut 을 써서 소리마다 장치를 따로 열기 때문에 서로 끊지 않는다.
// 주의: windows.h 충돌을 피하려고 PCH 와 게임 헤더를 쓰지 않는다 (CMakeLists 참고).
// 게임의 음량 설정은 따르지 않으므로 크기는 모드의 슬라이더로 조절한다.
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <list>
#include <memory>
#include <string>
#include <vector>

#include "Sound.h"

namespace sound {
namespace {
	struct Clip {
		WAVEFORMATEX format{};
		std::vector<std::int16_t> samples;
	};
	struct Voice {
		HWAVEOUT device = nullptr;
		WAVEHDR header{};
		std::vector<std::int16_t> samples;  // 재생이 끝날 때까지 살아 있어야 한다
	};

	Clip g_clips[kCount];
	std::list<std::unique_ptr<Voice>> g_voices;

	// 16비트 PCM 만 지원
	bool Read(const std::string& path, Clip& out)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in) return false;
		const std::vector<char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		if (data.size() < 12 || std::memcmp(data.data(), "RIFF", 4) != 0 || std::memcmp(data.data() + 8, "WAVE", 4) != 0) return false;
		for (std::size_t i = 12; i + 8 <= data.size();) {
			std::uint32_t size = 0;
			std::memcpy(&size, data.data() + i + 4, 4);
			const std::size_t body = i + 8;
			if (size > data.size() - body) return false;
			if (std::memcmp(data.data() + i, "fmt ", 4) == 0 && size >= 16) {
				std::memcpy(&out.format, data.data() + body, 16);
				out.format.cbSize = 0;
			} else if (std::memcmp(data.data() + i, "data", 4) == 0) {
				out.samples.resize(size / 2);
				std::memcpy(out.samples.data(), data.data() + body, out.samples.size() * 2);
			}
			i = body + size + (size & 1);
		}
		return out.format.wFormatTag == WAVE_FORMAT_PCM && out.format.wBitsPerSample == 16 && !out.samples.empty();
	}

	void Close(Voice& v)
	{
		waveOutReset(v.device);
		waveOutUnprepareHeader(v.device, &v.header, sizeof(v.header));
		waveOutClose(v.device);
	}
}

int Load()
{
	static const char* names[kCount] = { "stab", "draw", "blunt1", "blunt2", "parry1", "parry2" };
	int loaded = 0;
	for (int i = 0; i < kCount; ++i) {
		g_clips[i] = {};
		if (Read(std::string("Data/SKSE/Plugins/HMPCombat/sounds/") + names[i] + ".wav", g_clips[i]))
			++loaded;
		else
			g_clips[i].samples.clear();
	}
	return loaded;
}

void Play(Id id, float volume)
{
	Update();
	if (id < 0 || id >= kCount || volume <= 0.0f || g_clips[id].samples.empty()) return;
	if (g_voices.size() >= 6) {  // 동시 재생 제한: 가장 오래된 것부터 정리
		Close(*g_voices.front());
		g_voices.pop_front();
	}
	auto voice = std::make_unique<Voice>();
	voice->samples = g_clips[id].samples;
	const float gain = std::min(volume, 1.0f);
	for (auto& s : voice->samples) s = static_cast<std::int16_t>(static_cast<float>(s) * gain);
	if (waveOutOpen(&voice->device, WAVE_MAPPER, &g_clips[id].format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) return;
	voice->header.lpData = reinterpret_cast<LPSTR>(voice->samples.data());
	voice->header.dwBufferLength = static_cast<DWORD>(voice->samples.size() * 2);
	if (waveOutPrepareHeader(voice->device, &voice->header, sizeof(voice->header)) != MMSYSERR_NOERROR ||
		waveOutWrite(voice->device, &voice->header, sizeof(voice->header)) != MMSYSERR_NOERROR) {
		Close(*voice);
		return;
	}
	g_voices.push_back(std::move(voice));
}

void Update()
{
	g_voices.remove_if([](const std::unique_ptr<Voice>& v) {
		if (!(v->header.dwFlags & WHDR_DONE)) return false;
		Close(*v);
		return true;
	});
}

void StopAll()
{
	for (auto& v : g_voices) Close(*v);
	g_voices.clear();
}
}
