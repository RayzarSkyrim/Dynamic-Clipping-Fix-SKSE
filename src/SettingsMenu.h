#pragma once
// Settings menu page. Implemented in main.cpp.

namespace DCF
{

	namespace Menu
	{

		extern char bodyBuf[512];
		extern char ignoreBuf[512];
		extern char slotBuf[128];
		extern bool buffersLoaded;

		void __stdcall Render();

		// processing status line in the menu language
		std::string StatusText(const std::string& a_status);
	}
}
