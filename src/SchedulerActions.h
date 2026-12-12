#pragma once
// Scheduling entry points used across modules.

namespace DCF
{

	std::optional<std::uint64_t> MorphHash(RE::Actor* a_actor);

	// Main thread: recompute only when the actor's morph values really changed since the results.
	void RefreshActor(RE::FormID a_id);

	void Schedule(RE::FormID a_id, int a_delayMs, bool a_force);
}
