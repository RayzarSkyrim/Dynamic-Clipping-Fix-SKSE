// Holds the idle (auto vanity) camera while the menu or the mask painter is open.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	namespace Vanity
	{

		bool  g_held = false;
		bool  g_savedAllow = true;
		float g_savedTimer = 0.0f;

		void Tick()  // main thread
		{
			auto* cam = RE::PlayerCamera::GetSingleton();
			if (!cam || REL::Module::IsVR()) {
				return;
			}
			const bool open = (SKSEMenuFramework::IsInstalled() && SKSEMenuFramework::IsAnyBlockingWindowOpened()) ||
			                  (Paint::g_window && Paint::g_window->IsOpen);
			auto& d = cam->GetRuntimeData2();
			if (open) {
				if (!g_held) {
					g_held = true;
					g_savedAllow = d.allowAutoVanityMode;
					g_savedTimer = d.idleTimer;
				}
				d.allowAutoVanityMode = false;
				d.idleTimer = g_savedTimer;
			} else if (g_held) {
				g_held = false;
				d.allowAutoVanityMode = g_savedAllow;
				d.idleTimer = g_savedTimer;
			}
		}
	}
}
