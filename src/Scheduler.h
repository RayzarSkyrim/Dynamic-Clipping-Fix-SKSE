#pragma once
// Scheduling: debounced passes per actor, verification after other mods rebuild shapes, the scheduler thread.

namespace DCF
{

	void CheckAfterEvent(RE::FormID a_id);  // defined with the scheduler

	struct Due
	{
		std::chrono::steady_clock::time_point when;
		bool                                  force = false;
	};

	extern std::mutex                   g_schedLock;
	extern std::map<RE::FormID, Due>    g_due;
	extern std::multimap<std::chrono::steady_clock::time_point, RE::FormID> g_verify;
	extern std::set<RE::FormID>         g_eventReset;
	extern std::atomic<bool>            g_running;

	extern std::map<RE::FormID, std::chrono::steady_clock::time_point> g_refreshDue;

	// A body morph change (or a sign of one): recompute once no further change came for the delay.
	void ScheduleRefresh(RE::FormID a_id);

	void CheckAfterEvent(RE::FormID a_id);

	void ScheduleVerify(RE::FormID a_id);

	void MarkEvent(RE::FormID a_id);

	bool TakeEventReset(RE::FormID a_id);

	extern std::set<RE::FormID> g_morphReset;

	bool TakeMorphReset(RE::FormID a_id);
}
