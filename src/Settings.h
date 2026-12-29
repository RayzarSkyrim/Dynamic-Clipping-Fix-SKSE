#pragma once
// Settings (INI), constants and the selected-actor list. Implemented in main.cpp.

namespace DCF
{

	inline constexpr auto kVersionText = "1.1.0 (release)";
	inline constexpr std::uint32_t kCosaveID = 'DCFX';
	inline constexpr std::uint32_t kRecordSelected = 'SELA';
	inline constexpr std::uint32_t kRecordVersion = 1;    // old selected-actor list (read only: those actors become On)
	inline constexpr std::uint32_t kRecordActors = 'ACTF';  // per-actor fix on/off
	inline constexpr std::uint32_t kActorsVersion = 1;

	// ---------------------------------------------------------------- settings

	struct Settings
	{
		int   mode = 1;  // 0 = player only, 1 = player + selected actors, 2 = all loaded actors
		bool  includePlayer = true;
		bool  cullEnabled = true;
		bool  inflateEnabled = true;
		bool  matchBones = true;      // only use body parts weighted to the same bones as the piece
		bool  watchRebuilds = true;   // redo shapes another mod rebuilds later (e.g. body morph updates)
		int   torsoMode = 0;          // Auto shapes: 0 = hide the body under them, 1 = push them out (INI key TorsoMode)
		float coverDistance = 3.0f;   // max gap between body and torso piece to count as covered
		float cullMargin = 2.0f;      // body kept visible this far inside the cover's edges
		float clearance = 0.25f;      // inflated pieces are kept this far above the body
		float inflateSearch = 4.0f;   // only pieces within this distance of the body are fixed
		float smoothRadius = 1.5f;    // falloff of the push around fixed areas
		float maxPush = 4.0f;         // largest allowed push
		float maxDepth = 1.5f;        // body poking further through than this is left alone
		bool  handsFeetSeparate = true;  // vertices on hand/finger/foot/toe bones use their own limits
		float hfClearance = 0.10f;
		float hfMaxPush = 0.50f;
		float hfMaxDepth = 0.50f;
		bool  alphaPush = true;       // Auto in hide mode: see-through shapes are pushed out instead of hiding the body
		bool  morphRefresh = true;    // recompute after body morph changes (OBody, RaceMenu sliders, other morph mods)
		float morphDelay = 1.0f;      // seconds after the last morph update
		float postLoadDelay = 5.0f;   // seconds after a save is loaded before the one-time full refresh (0 = off)
		float periodicCheck = 3.0f;   // seconds between checks for shapes rewritten without notice (0 = off)
		int   hotkey = 0x42;          // F8 (DirectInput scan code); 0 = unbound
		int   globalHotkey = 0;       // switches the whole fix on/off; 0 = unbound (menu only)
		float nearbyRadius = 3000.0f; // Nearby actors page: scan radius in game units
		std::string bodyNames = "3BA,BaseShape,CBBE,UBE,BHUNP,Body";
		std::string ignoreNames = "cape,cloak,hair,virtual,collar";
		// body shapes that are never used as the body surface pieces are pushed out of (or take bone
		// weights from); still hidden under covering pieces like the rest of the body
		std::string notSurfaceNames = "BaseShapeVagina,BaseShapeAnus,3BA_Vagina,3BA_Anus";
		// the openings those shapes leave in the body are closed with a flat lid, for pushing only
		// (never shown, never hidden), so pieces are not pushed into the hole
		bool  fillBodyHoles = true;
		// pushed vertices in the crotch area take the body's bone weights there, so the push keeps
		// its direction in poses with the legs apart (independent of the bone weight matching above)
		bool  crotchWeights = true;
		std::string excludeSlots = "35,36,42";  // amulet, ring, circlet: Off in Auto mode
		// genital addons (Schlongs of Skyrim, The New Gentleman): never changed, never used as body
		// surface. Found by armor keyword (EditorID), SOS's genital armor list, TNG's skin slot 52,
		// or shape name.
		std::string genitalKeywords = "SOS_Genitals,TNG_AddonMale,TNG_AddonFemale";
		std::string genitalNames = "MaleGenitals,Schlong";
		bool        genitalSurface = false;  // still use their skin shapes as body surface (pieces pushed off them)
		std::string language = "en";  // menu language: a file in Translations/DynamicClippingFix, or "en"
		float limbCoverDistance = 1.5f;  // arms and legs: pieces must sit closer than this to hide them
		float gapMargin = 1.0f;          // extra edge margin per unit of gap between piece and body
		int   pushStyle = 0;             // 0 = follow the body closely, 1 = even (smooth, shape kept)
		std::string highlightColor = "00E5FF";  // glow colour (RRGGBB) for the Equipped armor page
		std::string highlightSource;            // effect shader to copy: EditorID or Plugin.esp|LocalID; empty = try a few vanilla ones
		// bone weight matching (animation clipping): off unless switched on here or per piece / shape
		bool  weightMatch = false;
		float weightDistance = 1.5f;   // full match for piece vertices this close to the body
		float weightFade = 1.5f;       // ... fading out over this much further
		float weightMaxLost = 0.3f;    // left alone where more of the body's weight is on bones the piece lacks (or physics bones)
		std::string dynamicBones = "hdtSSEPhysics_AutoRename";  // physics bones: never matched, the piece's weights on them kept
	};

	extern Settings              g_cfg;
	extern std::mutex            g_cfgLock;
	extern std::filesystem::path g_iniPath;

	std::vector<std::string> SplitNames(const std::string& a_list);

	bool NameMatches(std::string_view a_name, const std::vector<std::string>& a_tokens);

	std::string IniGet(const char* a_key, const std::string& a_def);

	void IniSet(const char* a_key, const std::string& a_value);

	void LoadSettings();

	void SaveSettings();

	Settings CopySettings();

	// ---------------------------------------------------------------- actors
	// Per-actor fix setting, two layers like the armor settings:
	//   save   - this save (co-save), by reference form ID: true = on, false = off
	//   shared - DynamicClippingFix_Overrides.json: "actors" by reference ("Plugin.esp|LLLLLL") and
	//            "actorBases" by base NPC, used by every save
	// No entry anywhere: the actor follows "Who is affected".

	extern std::mutex                        g_selLock;
	extern std::map<RE::FormID, bool>        g_actorFix;  // save layer
	extern std::map<RE::FormID, std::string> g_status;

	// whole fix on/off (stored in the shared file). Off: Auto shapes are left alone; shapes and pieces
	// given a mode or switched on in this save or the shared file are still handled.
	extern std::atomic<bool> g_fixEnabled;
}
