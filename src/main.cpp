// SKSE 진입점과 저장/로드 메시지 처리.
#include "PCH.h"
#include "Combat.h"
#include "Menu.h"
#include "Settings.h"

namespace {
	void OnMessage(SKSE::MessagingInterface::Message* msg)
	{
		switch (msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			Settings::Get().Load();
			combat::InstallHooks();
			menu::Register();
			SKSE::log::info("ready");
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			combat::Reset();
			break;
		case SKSE::MessagingInterface::kSaveGame:
			combat::ReleaseAll();
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* skse)
{
	SKSE::Init(skse);
	SKSE::log::info("runtime {}", REL::Module::get().version().string());
	return SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
}
