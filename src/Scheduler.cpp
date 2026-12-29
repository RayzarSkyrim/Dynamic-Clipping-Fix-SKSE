// Scheduling: debounced passes per actor, verification after other mods rebuild shapes, the scheduler thread.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	std::mutex                   g_schedLock;
	std::map<RE::FormID, Due>    g_due;
	std::multimap<std::chrono::steady_clock::time_point, RE::FormID> g_verify;
	std::set<RE::FormID>         g_eventReset;
	std::atomic<bool>            g_running{ false };

	std::map<RE::FormID, std::chrono::steady_clock::time_point> g_refreshDue;  // guarded by g_schedLock

	// A body morph change (or a sign of one): recompute once no further change came for the delay.
	void ScheduleRefresh(RE::FormID a_id)
	{
		const auto cfg = CopySettings();
		if (!cfg.morphRefresh || !IsTracked(a_id)) {
			return;
		}
		std::scoped_lock l(g_schedLock);
		g_refreshDue[a_id] = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(cfg.morphDelay * 1000.0f));
	}

	void CheckAfterEvent(RE::FormID a_id)
	{
		if (CopySettings().watchRebuilds && IsTracked(a_id)) {
			ScheduleVerify(a_id);
		}
	}

	void ScheduleVerify(RE::FormID a_id)
	{
		std::scoped_lock l(g_schedLock);
		const auto       now = std::chrono::steady_clock::now();
		for (auto ms : { 1000, 2000, 4000 }) {
			g_verify.insert({ now + std::chrono::milliseconds(ms), a_id });
		}
	}

	void MarkEvent(RE::FormID a_id)
	{
		std::scoped_lock l(g_schedLock);
		g_eventReset.insert(a_id);
	}

	bool TakeEventReset(RE::FormID a_id)
	{
		std::scoped_lock l(g_schedLock);
		return g_eventReset.erase(a_id) > 0;
	}

	std::set<RE::FormID> g_morphReset;  // guarded by g_schedLock

	bool TakeMorphReset(RE::FormID a_id)
	{
		std::scoped_lock l(g_schedLock);
		return g_morphReset.erase(a_id) > 0;
	}

	std::optional<std::uint64_t> MorphHash(RE::Actor* a_actor)
	{
		if (!Skee::g_iface || !a_actor) {
			return std::nullopt;
		}
		using VisitFn = void (*)(void*, RE::TESObjectREFR*, Skee::MorphValueVisitor&);
		auto**           vtable = *reinterpret_cast<void***>(Skee::g_iface);
		Skee::HashVisitor v;
		reinterpret_cast<VisitFn>(vtable[Skee::kVisitMorphValues])(Skee::g_iface, a_actor, v);
		return v.sum ^ (v.count * 0x94D049BB133111EBull);
	}

	// Main thread: recompute only when the actor's morph values really changed since the results.
	void RefreshActor(RE::FormID a_id)
	{
		auto it = g_states.find(a_id);
		auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
		if (it == g_states.end() || it->second.mods.empty() || !actor || !actor->Is3DLoaded()) {
			return;
		}
		if (it->second.busy) {
			std::scoped_lock l(g_schedLock);
			g_refreshDue[a_id] = std::chrono::steady_clock::now() + 300ms;
			return;
		}
		const auto h = MorphHash(actor);
		if (h && it->second.morphHash && *h == *it->second.morphHash) {
			return;  // rebuilt without a morph change: the stored result still fits
		}
		ProcessActor(a_id, false, true);
	}

	void Schedule(RE::FormID a_id, int a_delayMs, bool a_force)
	{
		std::scoped_lock l(g_schedLock);
		auto             when = std::chrono::steady_clock::now() + std::chrono::milliseconds(a_delayMs);
		auto [it, inserted] = g_due.try_emplace(a_id, Due{ when, a_force });
		if (!inserted) {
			it->second.when = std::max(it->second.when, when);  // debounce: run after the last request
			it->second.force |= a_force;
		}
	}

	void SchedulerLoop()
	{
		int  tick = 0;
		auto lastPeriodic = std::chrono::steady_clock::now();
		while (g_running) {
			if (tick % 5 == 0) {
				// shapes rewritten in place without any notice (no event, no rebuild): checked every few seconds
				const auto cfg = CopySettings();
				const auto now = std::chrono::steady_clock::now();
				if (cfg.watchRebuilds && cfg.periodicCheck > 0.0f &&
					now - lastPeriodic >= std::chrono::milliseconds(static_cast<int>(cfg.periodicCheck * 1000.0f))) {
					lastPeriodic = now;
					for (auto id : TrackedActors()) {
						SKSE::GetTaskInterface()->AddTask([id]() { Verify(id); });
					}
				}
			}
			if (Highlight::g_any) {
				SKSE::GetTaskInterface()->AddTask([]() { Highlight::TickPaused(0.1f); });
			}
			if (tick % 2 == 0) {
				SKSE::GetTaskInterface()->AddTask([]() { Vanity::Tick(); });
			}
			if (++tick % 10 == 0) {
				SKSE::GetTaskInterface()->AddTask([]() {
					PurgeGraveyard();  // frees old mesh copies; checks nothing
				});
			}
			std::this_thread::sleep_for(100ms);
			std::vector<std::pair<RE::FormID, bool>> run;
			std::vector<RE::FormID>                  verify;
			std::vector<RE::FormID>                  refresh;
			{
				std::scoped_lock l(g_schedLock);
				const auto       now = std::chrono::steady_clock::now();
				while (!g_verify.empty() && g_verify.begin()->first <= now) {
					verify.push_back(g_verify.begin()->second);
					g_verify.erase(g_verify.begin());
				}
				for (auto it = g_due.begin(); it != g_due.end();) {
					if (it->second.when <= now) {
						run.push_back({ it->first, it->second.force });
						it = g_due.erase(it);
					} else {
						++it;
					}
				}
				for (auto it = g_refreshDue.begin(); it != g_refreshDue.end();) {
					if (it->second <= now) {
						refresh.push_back(it->first);
						it = g_refreshDue.erase(it);
					} else {
						++it;
					}
				}
			}
			for (auto id : refresh) {
				SKSE::GetTaskInterface()->AddTask([id]() { RefreshActor(id); });
			}
			for (auto [id, force] : run) {
				SKSE::GetTaskInterface()->AddTask([id, force]() { ProcessActor(id, force); });
			}
			for (auto id : verify) {
				SKSE::GetTaskInterface()->AddTask([id]() { Verify(id); });
			}
		}
	}

	std::vector<RE::FormID> CandidateActors(const Settings& a_cfg)
	{
		std::vector<RE::FormID> ids;
		ids.push_back(0x14);
		if (a_cfg.mode == 1) {
			auto on = ActorsSetOn();  // this save's and the shared file's (loaded actors)
			ids.insert(ids.end(), on.begin(), on.end());
		} else if (a_cfg.mode == 2) {
			if (auto pl = RE::ProcessLists::GetSingleton()) {
				for (auto& h : pl->highActorHandles) {
					if (auto a = h.get()) {
						ids.push_back(a->GetFormID());
					}
				}
			}
		}
		return ids;
	}

	// Settings changed or "Reapply now": rebuild everyone from their original shapes.
	void ReapplyAll()
	{
		SKSE::GetTaskInterface()->AddTask([]() {
			const auto           cfg = CopySettings();
			std::set<RE::FormID> ids;
			for (auto& [id, s] : g_states) {
				ids.insert(id);
			}
			for (auto id : CandidateActors(cfg)) {
				ids.insert(id);
			}
			for (auto id : ids) {
				Schedule(id, 0, true);
			}
		});
	}
}
