#pragma once
namespace combat {
	void InstallHooks();
	void Reset();       // 로드/새 게임: 상태만 폐기
	bool IsProtected(RE::Actor* a);  // 뒤잡/앞잡 처리 중이거나 일어나는 중인 NPC
	void ReleaseAll();  // 저장 직전: NPC를 정상 상태로 되돌림
}
