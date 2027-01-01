#pragma once
// 첨부 WAV 재생 (ESP 불필요). 파일: Data/SKSE/Plugins/HMPCombat/sounds/
namespace sound {
	enum Id { kStab, kDraw, kBlunt1, kBlunt2, kParry1, kParry2, kCount };
	int Load();                       // 읽은 파일 수
	void Play(Id id, float volume);   // volume 0~1. 여러 소리가 겹쳐 재생된다
	void Update();                    // 끝난 소리 정리
	void StopAll();
}
