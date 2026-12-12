#pragma once
// Which actors are handled. Implemented in main.cpp.

namespace DCF
{

	bool IsSelected(RE::FormID a_id);

	void SetStatus(RE::FormID a_id, std::string a_text);

	bool IsEligible(RE::Actor* a_actor, const Settings& a_cfg);
}
