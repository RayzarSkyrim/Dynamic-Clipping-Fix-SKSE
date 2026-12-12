#pragma once
// Holds the idle (auto vanity) camera while the menu or the mask painter is open.

namespace DCF
{

	namespace Highlight
	{

		void TickPaused(float a_dt);
		void Sync(RE::FormID a_actor, const std::vector<std::tuple<RE::FormID, std::string, RE::BSGeometry*>>& a_shapes);
		void Clear();
		void StopAll();
		extern std::atomic<bool> g_any;
	}

	namespace Paint
	{

		extern SKSEMenuFramework::Model::WindowInterface* g_window;
	}

	namespace Vanity
	{

		extern bool  g_held;
		extern bool  g_savedAllow;
		extern float g_savedTimer;

		void Tick();
	}
}
