#pragma once
// Menu registration, SKSE messages and logging. Implemented in main.cpp.

namespace DCF
{

	void RegisterMenu();

	// ---------------------------------------------------------------- plugin

	extern std::atomic<std::uint32_t> g_loadGen;

	void OnMessage(SKSE::MessagingInterface::Message* a_msg);

	void InitLog();
}
