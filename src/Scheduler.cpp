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

	std::multimap<std::chrono::steady_clock::time_point, RE::FormID> g_earlyDue;  // guarded by g_schedLock

	namespace
	{
		constexpr RE::FormID  kPlayer = 0x14;
		constexpr std::size_t kMaxComputing = 3;  // other actors computed at the same time
		constexpr auto        kStartGap = 80ms;   // between two other actors' shapes being copied
		constexpr auto        kApplyGap = 15ms;   // between two other actors' results being applied
		constexpr auto        kSettle = 1500ms;   // for new 3D and its body morphs to be in place
		constexpr auto        kMaxWait = 3s;      // further events put a pass off no longer than this

		std::mutex                        g_finishedLock;
		std::vector<std::shared_ptr<Job>> g_finished;
	}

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
		const auto       now = std::chrono::steady_clock::now();
		const auto       when = now + std::chrono::milliseconds(a_delayMs);
		auto [it, inserted] = g_due.try_emplace(a_id, Due{ when, when, now, a_force });
		if (!inserted) {
			auto& d = it->second;
			d.last = std::max(d.last, when);  // debounce: run after the last request
			d.force |= a_force;
			// a steady stream of events can't hold a pass back for good: it then runs in between, and
			// once more after the last request (settings changes still wait for the last one)
			d.when = d.force ? d.last : std::min(d.last, std::max(d.when, d.first + kMaxWait));
		}
	}

	// Armor taken off: the body it hid is shown again soon, ahead of the normal pass. Twice, as the
	// piece may still be attached (or the one replacing it not yet) the first time; a pass that finds nothing new costs next to nothing.
	void ScheduleEarly(RE::FormID a_id)
	{
		std::scoped_lock l(g_schedLock);
		const auto       now = std::chrono::steady_clock::now();
		for (auto ms : { 200, 500 }) {
			g_earlyDue.insert({ now + std::chrono::milliseconds(ms), a_id });
		}
	}

	// Body armor put on: the body shape is replaced with it, which needs the normal wait.
	void CancelEarly(RE::FormID a_id)
	{
		std::scoped_lock l(g_schedLock);
		std::erase_if(g_earlyDue, [&](auto& e) { return e.second == a_id; });
	}

	// The loading screen closed: RaceMenu applies the body morphs of everyone that loaded in the
	// first moments after it, so the wait starts now.
	void RestartWaits()
	{
		std::scoped_lock l(g_schedLock);
		const auto       now = std::chrono::steady_clock::now();
		for (auto& [id, d] : g_due) {
			d.first = now;
			d.last = std::max(d.last, now + kSettle);
			d.when = d.last;
		}
	}

	void ClearScheduled()
	{
		{
			std::scoped_lock l(g_schedLock);
			g_due.clear();
			g_earlyDue.clear();
			g_refreshDue.clear();
			g_verify.clear();
			g_eventReset.clear();
			g_morphReset.clear();
		}
		std::scoped_lock l(g_finishedLock);
		g_finished.clear();
	}

	// Main thread: runs the passes that are due. The player's always run at once. Other actors start
	// one at a time and only a few are computed together, so many due at the same moment (entering a
	// busy cell, "Reapply now") don't land in one frame.
	void RunPasses()
	{
		enum class Kind
		{
			kNormal,
			kEarly,
			kRefresh
		};
		struct Pass
		{
			std::chrono::steady_clock::time_point when;
			RE::FormID                            id;
			Kind                                  kind;
		};
		const auto        now = std::chrono::steady_clock::now();
		std::vector<Pass> passes;
		{
			std::scoped_lock l(g_schedLock);
			for (auto& [id, d] : g_due) {
				if (d.when <= now) {
					passes.push_back({ d.when, id, Kind::kNormal });
				}
			}
			std::set<RE::FormID> early;
			for (auto it = g_earlyDue.begin(); it != g_earlyDue.end() && it->first <= now; ++it) {
				if (early.insert(it->second).second) {
					passes.push_back({ it->first, it->second, Kind::kEarly });
				}
			}
			for (auto& [id, when] : g_refreshDue) {
				if (when <= now) {
					passes.push_back({ when, id, Kind::kRefresh });
				}
			}
		}
		if (passes.empty()) {
			return;
		}
		std::stable_sort(passes.begin(), passes.end(), [](const Pass& a, const Pass& b) {
			if ((a.id == kPlayer) != (b.id == kPlayer)) {
				return a.id == kPlayer;
			}
			return a.when < b.when;  // longest waiting first
		});
		const auto cfg = CopySettings();
		auto       isBusy = [](RE::FormID a_id) {
			auto it = g_states.find(a_id);
			return it != g_states.end() && it->second.busy;
		};
		auto*       ui = RE::UI::GetSingleton();
		const bool  loading = ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
		std::size_t computing = std::count_if(g_states.begin(), g_states.end(), [](auto& s) { return s.second.busy && s.first != kPlayer; });
		static std::chrono::steady_clock::time_point lastStart{};  // main thread only
		for (auto& p : passes) {
			const bool wasBusy = isBusy(p.id);
			if (loading || (p.id != kPlayer && !wasBusy && (computing >= kMaxComputing || now - lastStart < kStartGap))) {
				// actors with nothing to copy (unloaded, not handled) are only cleaned up: no need to wait
				auto actor = RE::TESForm::LookupByID<RE::Actor>(p.id);
				if (actor && actor->Is3DLoaded() && IsEligible(actor, cfg)) {
					continue;  // stays due for the next tick
				}
			}
			bool force = false;
			{
				std::scoped_lock l(g_schedLock);
				if (p.kind == Kind::kNormal) {
					auto it = g_due.find(p.id);
					if (it == g_due.end() || it->second.when > now) {
						continue;
					}
					force = it->second.force;
					if (it->second.last > now) {  // ran in between: once more after the last request
						it->second = Due{ std::min(it->second.last, now + kMaxWait), it->second.last, now, false };
					} else {
						g_due.erase(it);
					}
				} else if (p.kind == Kind::kEarly) {
					std::erase_if(g_earlyDue, [&](auto& e) { return e.second == p.id && e.first <= now; });
				} else {
					auto it = g_refreshDue.find(p.id);
					if (it == g_refreshDue.end() || it->second > now) {
						continue;
					}
					g_refreshDue.erase(it);
				}
			}
			switch (p.kind) {
			case Kind::kNormal:
				ProcessActor(p.id, force);
				break;
			case Kind::kEarly:
				ProcessActor(p.id, false, false, true);
				break;
			case Kind::kRefresh:
				RefreshActor(p.id);
				break;
			}
			if (p.id != kPlayer && !wasBusy && isBusy(p.id)) {
				++computing;
				lastStart = now;
			}
		}
	}

	// Main thread: applies computed results - the player's at once, one other actor's per frame.
	void ApplyFinished()
	{
		static std::chrono::steady_clock::time_point lastApply{};  // main thread only
		std::vector<std::shared_ptr<Job>>            jobs;
		const auto                                   now = std::chrono::steady_clock::now();
		{
			std::scoped_lock l(g_finishedLock);
			bool             other = now - lastApply >= kApplyGap;
			for (auto it = g_finished.begin(); it != g_finished.end();) {
				const bool player = (*it)->actor == kPlayer;
				if (player || other) {
					other = other && player;
					jobs.push_back(std::move(*it));
					it = g_finished.erase(it);
				} else {
					++it;
				}
			}
		}
		for (auto& job : jobs) {
			FinishJob(job);
			if (job->actor != kPlayer) {
				lastApply = std::chrono::steady_clock::now();
			}
		}
	}

	void QueueFinished(std::shared_ptr<Job> a_job)
	{
		{
			std::scoped_lock l(g_finishedLock);
			g_finished.push_back(std::move(a_job));
		}
		SKSE::GetTaskInterface()->AddTask([]() { ApplyFinished(); });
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
			std::vector<RE::FormID> verify;
			bool                    due = false;
			{
				std::scoped_lock l(g_schedLock);
				const auto       now = std::chrono::steady_clock::now();
				while (!g_verify.empty() && g_verify.begin()->first <= now) {
					verify.push_back(g_verify.begin()->second);
					g_verify.erase(g_verify.begin());
				}
				due = (!g_earlyDue.empty() && g_earlyDue.begin()->first <= now) ||
				      std::any_of(g_due.begin(), g_due.end(), [&](auto& d) { return d.second.when <= now; }) ||
				      std::any_of(g_refreshDue.begin(), g_refreshDue.end(), [&](auto& d) { return d.second <= now; });
			}
			if (due) {
				SKSE::GetTaskInterface()->AddTask([]() { RunPasses(); });
			}
			bool finished;
			{
				std::scoped_lock l(g_finishedLock);
				finished = !g_finished.empty();
			}
			if (finished) {
				SKSE::GetTaskInterface()->AddTask([]() { ApplyFinished(); });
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
				for (auto* list : { &pl->highActorHandles, &pl->middleHighActorHandles }) {
					for (auto& h : *list) {
						if (auto a = h.get(); a && a->Is3DLoaded()) {
							ids.push_back(a->GetFormID());
						}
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
