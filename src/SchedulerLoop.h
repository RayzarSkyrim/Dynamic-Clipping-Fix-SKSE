#pragma once
// Scheduler thread and reapplying to every handled actor.

namespace DCF
{

	void SchedulerLoop();

	std::vector<RE::FormID> CandidateActors(const Settings& a_cfg);

	// Settings changed or "Reapply now": rebuild everyone from their original shapes.
	void ReapplyAll();
}
