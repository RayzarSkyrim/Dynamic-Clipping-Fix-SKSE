#pragma once
// SKSE co-save: selected actors and this save's armor settings.

namespace DCF
{

	// ---------------------------------------------------------------- cosave

	void OnSave(SKSE::SerializationInterface* a_intfc);

	Mode ReadMode(std::uint8_t a_v);

	void ReadOverrides(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version, std::map<RE::FormID, ArmorOverride>& a_out);

	void OnLoad(SKSE::SerializationInterface* a_intfc);

	void OnRevert(SKSE::SerializationInterface*);
}
