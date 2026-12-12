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
	}
}
