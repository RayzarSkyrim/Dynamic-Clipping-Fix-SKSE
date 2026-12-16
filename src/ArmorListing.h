#pragma once
// Equipped armor listing for the menu.

namespace DCF
{

	namespace Listing
	{

		struct LShape
		{
			std::string   name;
			std::uint32_t verts = 0;
			std::uint32_t copies = 1;
			bool          seeThrough = false;
			std::string   alphaInfo;
			bool          skin = false;
			Mode          mode = Mode::kAuto;
			Source        source = Source::kDefault;
			bool          on = true;
			Source        onSource = Source::kDefault;
			std::string   key;  // normalized name, as stored
			OwnWeights    weights;              // its own bone weight setting
			bool          weightsOn = false;    // bone weight matching in effect for it
			std::string   effect;
			std::vector<RE::NiPointer<RE::BSGeometry>> geoms;  // every attached copy (for the glow)
		};

		struct LArmor
		{
			RE::FormID          form = 0;
			std::string         name;
			std::string         plugin;
			std::string         slots;
			bool                isSkin = false;
			bool                canShare = false;
			bool                hasSave = false;  // this save has its own settings for it
			bool                on = true;
			Source              onSource = Source::kDefault;
			Mode                mode = Mode::kAuto;
			Source              source = Source::kDefault;
			OwnWeights          weights;               // the piece's own bone weight setting
			bool                weightsGlobal = false;  // the main setting
			const RE::TESForm*  item = nullptr;
			std::vector<LShape> shapes;
		};

		extern std::mutex          lock;
		extern std::string         bodyName;
		extern BodyId              bodyId;
		extern RE::FormID          actor;
		extern std::string         note;
		extern std::vector<LArmor> armors;
		extern std::atomic<bool>   pending;
		extern std::atomic<bool>   stale;
		extern std::chrono::steady_clock::time_point last;

		std::string SlotText(RE::TESForm* a_item);

		// Main thread.
		void Build(RE::FormID a_id);

		// Menu thread: refresh the listing now and then while the page is open.
		void RequestIfDue();
	}

	// A mode changed in the menu: every affected actor is redone shortly after the last change.
	void ApplyModeChange();
}
