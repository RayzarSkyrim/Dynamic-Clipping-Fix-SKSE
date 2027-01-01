#pragma once
// Which actors are handled. Implemented in main.cpp (actor settings in ArmorOverrides.cpp).

namespace DCF
{

	// Fix setting of one actor: this save first, then the shared file by reference, then by base NPC.
	enum class ActorSource : std::uint8_t
	{
		kDefault,  // no entry: follows "Who is affected"
		kSave,
		kSharedRef,
		kSharedBase
	};
	inline constexpr const char* kActorSourceNames[] = { "default", "this save", "shared", "shared, by base NPC" };

	struct ActorFixResolved
	{
		std::optional<bool> on;
		ActorSource         source = ActorSource::kDefault;
	};

	// keys of the shared file ("Plugin.esp|LLLLLL"); empty when the actor or its base was created in game
	std::string ActorRefKey(const RE::Actor* a_actor);
	std::string ActorBaseKey(RE::Actor* a_actor);
	const RE::TESNPC* ActorBaseForm(RE::Actor* a_actor);  // leveled spawns: the NPC they were made from

	ActorFixResolved ResolveActorFix(RE::Actor* a_actor);

	// this save's own entry (none: no entry)
	std::optional<bool> SaveActorFix(RE::FormID a_id);
	void SetSaveActorFix(RE::FormID a_id, std::optional<bool> a_on);

	// shared entries; a_base: the base NPC entry instead of the reference's (writes the file)
	std::optional<bool> SharedActorFix(RE::Actor* a_actor, bool a_base);
	void SetSharedActorFix(RE::Actor* a_actor, bool a_base, std::optional<bool> a_on);

	// actors with the fix explicitly on (this save, or shared and currently loaded)
	std::vector<RE::FormID> ActorsSetOn();

	bool IsSelected(RE::FormID a_id);

	void SetStatus(RE::FormID a_id, std::string a_text);

	// Humanoid race: the ones the Nearby actors page lists, and "All nearby actors" handles.
	bool IsHumanoid(RE::Actor* a_actor);

	bool IsEligible(RE::Actor* a_actor, const Settings& a_cfg);

	// global on/off; a_save writes the shared file
	void SetFixEnabled(bool a_on, bool a_announce);
}
