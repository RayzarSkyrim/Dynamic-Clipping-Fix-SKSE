// Dynamic Clipping Fix 1.1.1 (release)
//
// Reduces clipping between bodies and outfits at runtime, per armor shape:
//  - Hide body (culling): body triangles covered by the shape are hidden, keeping a margin of
//    visible body along its edges.
//  - Push out (inflation): the shape is pushed out of the body where it dips into or touches it,
//    with a smooth falloff.
// Auto shapes follow the global choice; in hide mode see-through shapes are pushed out instead.
// Any shape or piece can be set by hand (Equipped armor page).
//
// Each affected shape gets its own copy of its skin partition (engine deep copy), so other
// actors using the same mesh are untouched. Changes are made on equip, 3D load and whenever
// the shape's skin partition is replaced (for example when body morphs are reapplied).
//
// main.cpp: settings (INI), the selected-actor list, the Settings menu page and the plugin entry points.
// Everything else lives in its own module (see DCF.h).

#include "PCH.h"
#include "DCF.h"

SKSEPluginInfo(
	.Version = REL::Version{ 1, 1, 1, 0 },
	.Name = "DynamicClippingFix"sv,
	.Author = "RayzarSkyrim"sv,
	.StructCompatibility = SKSE::StructCompatibility::Independent,
	.RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary)

namespace DCF
{

	Settings              g_cfg;
	std::mutex            g_cfgLock;
	std::filesystem::path g_iniPath;

	std::vector<std::string> SplitNames(const std::string& a_list)
	{
		std::vector<std::string> out;
		std::string              cur;
		auto                     flush = [&]() {
            auto b = cur.find_first_not_of(" \t");
            auto e = cur.find_last_not_of(" \t");
            if (b != std::string::npos) {
                std::string s = cur.substr(b, e - b + 1);
                std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                out.push_back(std::move(s));
            }
            cur.clear();
		};
		for (char c : a_list) {
			if (c == ',' || c == ';') {
				flush();
			} else {
				cur += c;
			}
		}
		flush();
		return out;
	}

	bool NameMatches(std::string_view a_name, const std::vector<std::string>& a_tokens)
	{
		std::string lower(a_name);
		std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		for (auto& t : a_tokens) {
			if (!t.empty() && lower.find(t) != std::string::npos) {
				return true;
			}
		}
		return false;
	}

	std::string IniGet(const char* a_key, const std::string& a_def)
	{
		char buf[1024]{};
		GetPrivateProfileStringA("Settings", a_key, a_def.c_str(), buf, sizeof(buf), g_iniPath.string().c_str());
		return buf;
	}

	void IniSet(const char* a_key, const std::string& a_value)
	{
		WritePrivateProfileStringA("Settings", a_key, a_value.c_str(), g_iniPath.string().c_str());
	}

	void LoadSettings()
	{
		g_iniPath = std::filesystem::absolute("Data/SKSE/Plugins/DynamicClippingFix.ini");
		std::scoped_lock l(g_cfgLock);
		Settings         d;
		auto             f = [](const char* k, float def) {
            try {
                return std::stof(IniGet(k, std::format("{}", def)));
            } catch (...) {
                return def;
            }
		};
		auto i = [](const char* k, int def) {
			try {
				return std::stoi(IniGet(k, std::to_string(def)), nullptr, 0);
			} catch (...) {
				return def;
			}
		};
		g_cfg.mode = std::clamp(i("Mode", d.mode), 0, 2);
		g_cfg.includePlayer = i("IncludePlayer", d.includePlayer) != 0;
		g_cfg.cullEnabled = i("CullEnabled", d.cullEnabled) != 0;
		g_cfg.inflateEnabled = i("InflateEnabled", d.inflateEnabled) != 0;
		g_cfg.torsoMode = std::clamp(i("TorsoMode", d.torsoMode), 0, 1);
		g_cfg.matchBones = i("MatchBones", d.matchBones) != 0;
		g_cfg.watchRebuilds = i("WatchRebuilds", d.watchRebuilds) != 0;
		g_cfg.coverDistance = std::clamp(f("CoverDistance", d.coverDistance), 0.1f, 20.0f);
		g_cfg.cullMargin = std::clamp(f("CullMargin", d.cullMargin), 0.0f, 20.0f);
		g_cfg.clearance = std::clamp(f("Clearance", d.clearance), 0.0f, 5.0f);
		g_cfg.inflateSearch = std::clamp(f("InflateSearch", d.inflateSearch), 0.1f, 20.0f);
		g_cfg.smoothRadius = std::clamp(f("SmoothRadius", d.smoothRadius), 0.0f, 20.0f);
		g_cfg.maxPush = std::clamp(f("MaxPush", d.maxPush), 0.0f, 20.0f);
		g_cfg.maxDepth = std::clamp(f("MaxDepth", d.maxDepth), 0.1f, 20.0f);
		g_cfg.handsFeetSeparate = i("HandsFeetSeparate", d.handsFeetSeparate) != 0;
		g_cfg.hfClearance = std::clamp(f("HandsFeetClearance", d.hfClearance), 0.0f, 5.0f);
		g_cfg.hfMaxPush = std::clamp(f("HandsFeetMaxPush", d.hfMaxPush), 0.0f, 20.0f);
		g_cfg.hfMaxDepth = std::clamp(f("HandsFeetMaxDepth", d.hfMaxDepth), 0.1f, 20.0f);
		g_cfg.alphaPush = i("AlphaPiecesPush", d.alphaPush) != 0;
		g_cfg.morphRefresh = i("UpdateOnMorphChange", d.morphRefresh) != 0;
		g_cfg.morphDelay = std::clamp(f("MorphUpdateDelay", d.morphDelay), 0.2f, 10.0f);
		g_cfg.postLoadDelay = std::clamp(f("PostLoadRefreshDelay", d.postLoadDelay), 0.0f, 30.0f);
		g_cfg.periodicCheck = std::clamp(f("PeriodicCheckInterval", d.periodicCheck), 0.0f, 30.0f);
		g_cfg.hotkey = std::clamp(i("Hotkey", d.hotkey), 0, 255);
		g_cfg.globalHotkey = std::clamp(i("GlobalToggleHotkey", d.globalHotkey), 0, 255);
		g_cfg.nearbyRadius = std::clamp(f("NearbyScanRadius", d.nearbyRadius), 100.0f, 20000.0f);
		g_cfg.genitalKeywords = IniGet("GenitalAddonKeywords", d.genitalKeywords);
		g_cfg.genitalNames = IniGet("GenitalAddonShapeNames", d.genitalNames);
		g_cfg.genitalSurface = i("GenitalAddonsAsBodySurface", d.genitalSurface) != 0;
		g_cfg.bodyNames = IniGet("BodyShapeNames", d.bodyNames);
		g_cfg.ignoreNames = IniGet("IgnoreShapeNames", d.ignoreNames);
		g_cfg.notSurfaceNames = IniGet("NotBodySurfaceNames", d.notSurfaceNames);
		g_cfg.fillBodyHoles = i("FillBodyHoles", d.fillBodyHoles) != 0;
		g_cfg.crotchWeights = i("CrotchBodyWeights", d.crotchWeights) != 0;
		g_cfg.excludeSlots = IniGet("ExcludeSlots", d.excludeSlots);
		g_cfg.language = IniGet("Language", d.language);
		g_cfg.limbCoverDistance = std::clamp(f("LimbCoverDistance", d.limbCoverDistance), 0.1f, 10.0f);
		g_cfg.gapMargin = std::clamp(f("GapMarginFactor", d.gapMargin), 0.0f, 10.0f);
		g_cfg.pushStyle = std::clamp(i("PushStyle", d.pushStyle), 0, 1);
		g_cfg.highlightColor = IniGet("HighlightColor", d.highlightColor);
		g_cfg.highlightSource = IniGet("HighlightShaderSource", d.highlightSource);
		g_cfg.weightMatch = i("BoneWeightMatching", d.weightMatch) != 0;
		g_cfg.weightDistance = std::clamp(f("BoneWeightDistance", d.weightDistance), 0.0f, 10.0f);
		g_cfg.weightFade = std::clamp(f("BoneWeightFade", d.weightFade), 0.0f, 10.0f);
		g_cfg.weightMaxLost = std::clamp(f("BoneWeightMaxLost", d.weightMaxLost), 0.0f, 1.0f);
		g_cfg.dynamicBones = IniGet("PhysicsBoneNames", d.dynamicBones);
	}

	void SaveSettings()
	{
		Settings s;
		{
			std::scoped_lock l(g_cfgLock);
			s = g_cfg;
		}
		IniSet("Mode", std::to_string(s.mode));
		IniSet("IncludePlayer", s.includePlayer ? "1" : "0");
		IniSet("CullEnabled", s.cullEnabled ? "1" : "0");
		IniSet("InflateEnabled", s.inflateEnabled ? "1" : "0");
		IniSet("TorsoMode", std::to_string(s.torsoMode));
		IniSet("MatchBones", s.matchBones ? "1" : "0");
		IniSet("WatchRebuilds", s.watchRebuilds ? "1" : "0");
		IniSet("CoverDistance", std::format("{:.2f}", s.coverDistance));
		IniSet("CullMargin", std::format("{:.2f}", s.cullMargin));
		IniSet("Clearance", std::format("{:.2f}", s.clearance));
		IniSet("InflateSearch", std::format("{:.2f}", s.inflateSearch));
		IniSet("SmoothRadius", std::format("{:.2f}", s.smoothRadius));
		IniSet("MaxPush", std::format("{:.2f}", s.maxPush));
		IniSet("MaxDepth", std::format("{:.2f}", s.maxDepth));
		IniSet("HandsFeetSeparate", s.handsFeetSeparate ? "1" : "0");
		IniSet("HandsFeetClearance", std::format("{:.2f}", s.hfClearance));
		IniSet("HandsFeetMaxPush", std::format("{:.2f}", s.hfMaxPush));
		IniSet("HandsFeetMaxDepth", std::format("{:.2f}", s.hfMaxDepth));
		IniSet("AlphaPiecesPush", s.alphaPush ? "1" : "0");
		IniSet("UpdateOnMorphChange", s.morphRefresh ? "1" : "0");
		IniSet("MorphUpdateDelay", std::format("{:.2f}", s.morphDelay));
		IniSet("PostLoadRefreshDelay", std::format("{:.1f}", s.postLoadDelay));
		IniSet("PeriodicCheckInterval", std::format("{:.1f}", s.periodicCheck));
		IniSet("Hotkey", std::format("0x{:02X}", s.hotkey));
		IniSet("GlobalToggleHotkey", std::format("0x{:02X}", s.globalHotkey));
		IniSet("NearbyScanRadius", std::format("{:.0f}", s.nearbyRadius));
		IniSet("GenitalAddonKeywords", s.genitalKeywords);
		IniSet("GenitalAddonShapeNames", s.genitalNames);
		IniSet("GenitalAddonsAsBodySurface", s.genitalSurface ? "1" : "0");
		IniSet("BodyShapeNames", s.bodyNames);
		WritePrivateProfileStringA("Settings", "InflateShapeNames", nullptr, g_iniPath.string().c_str());  // removed setting
		IniSet("IgnoreShapeNames", s.ignoreNames);
		IniSet("NotBodySurfaceNames", s.notSurfaceNames);
		IniSet("FillBodyHoles", s.fillBodyHoles ? "1" : "0");
		IniSet("CrotchBodyWeights", s.crotchWeights ? "1" : "0");
		IniSet("ExcludeSlots", s.excludeSlots);
		IniSet("Language", s.language);
		IniSet("LimbCoverDistance", std::format("{:.2f}", s.limbCoverDistance));
		IniSet("GapMarginFactor", std::format("{:.2f}", s.gapMargin));
		IniSet("PushStyle", std::to_string(s.pushStyle));
		IniSet("HighlightColor", s.highlightColor);
		IniSet("HighlightShaderSource", s.highlightSource);
		IniSet("BoneWeightMatching", s.weightMatch ? "1" : "0");
		IniSet("BoneWeightDistance", std::format("{:.2f}", s.weightDistance));
		IniSet("BoneWeightFade", std::format("{:.2f}", s.weightFade));
		IniSet("BoneWeightMaxLost", std::format("{:.2f}", s.weightMaxLost));
		IniSet("PhysicsBoneNames", s.dynamicBones);
	}

	Settings CopySettings()
	{
		std::scoped_lock l(g_cfgLock);
		return g_cfg;
	}

	// ---------------------------------------------------------------- actors

	std::mutex                        g_selLock;
	std::map<RE::FormID, bool>        g_actorFix;  // this save: true = on, false = off
	std::map<RE::FormID, std::string> g_status;    // per-actor summary for the menu
	std::atomic<bool>                 g_fixEnabled{ true };

	std::string ActorRefKey(const RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsPlayerRef() || a_actor->IsDynamicForm()) {
			return {};  // the player is the same form in every save; references made in game have no stable key
		}
		return FormKey(a_actor);
	}

	const RE::TESNPC* ActorBaseForm(RE::Actor* a_actor)
	{
		auto* npc = a_actor ? a_actor->GetActorBase() : nullptr;
		if (npc && npc->IsDynamicForm()) {
			// spawned from a leveled list: the temporary base was made from this NPC
			if (auto* lvl = a_actor->extraList.GetByType<RE::ExtraLeveledCreature>(); lvl && lvl->templateBase) {
				if (auto* t = lvl->templateBase->As<RE::TESNPC>()) {
					npc = t;
				}
			}
		}
		return npc;
	}

	std::string ActorBaseKey(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsPlayerRef()) {
			return {};
		}
		auto* npc = ActorBaseForm(a_actor);
		return npc && !npc->IsDynamicForm() ? FormKey(npc) : std::string{};
	}

	std::optional<bool> SaveActorFix(RE::FormID a_id)
	{
		std::scoped_lock l(g_selLock);
		if (auto it = g_actorFix.find(a_id); it != g_actorFix.end()) {
			return it->second;
		}
		return std::nullopt;
	}

	void SetSaveActorFix(RE::FormID a_id, std::optional<bool> a_on)
	{
		std::scoped_lock l(g_selLock);
		if (a_on) {
			g_actorFix[a_id] = *a_on;
		} else {
			g_actorFix.erase(a_id);
		}
	}

	std::optional<bool> SharedActorFix(RE::Actor* a_actor, bool a_base)
	{
		const auto key = a_base ? ActorBaseKey(a_actor) : ActorRefKey(a_actor);
		if (key.empty()) {
			return std::nullopt;
		}
		std::scoped_lock l(g_ovLock);
		auto&            m = a_base ? g_sharedActorBases : g_sharedActorRefs;
		if (auto it = m.find(key); it != m.end()) {
			return it->second.on;
		}
		return std::nullopt;
	}

	void SetSharedActorFix(RE::Actor* a_actor, bool a_base, std::optional<bool> a_on)
	{
		const auto key = a_base ? ActorBaseKey(a_actor) : ActorRefKey(a_actor);
		if (key.empty()) {
			return;
		}
		std::string name;
		if (a_base) {
			auto* npc = ActorBaseForm(a_actor);
			name = npc ? npc->GetName() : "";
		} else {
			name = a_actor->GetDisplayFullName();
		}
		std::scoped_lock l(g_ovLock);
		auto&            m = a_base ? g_sharedActorBases : g_sharedActorRefs;
		if (a_on) {
			m[key] = SharedActor{ name, *a_on };
		} else {
			m.erase(key);
		}
		WriteSharedLocked();
	}

	ActorFixResolved ResolveActorFix(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return {};
		}
		if (auto v = SaveActorFix(a_actor->GetFormID())) {
			return { v, ActorSource::kSave };
		}
		if (auto v = SharedActorFix(a_actor, false)) {
			return { v, ActorSource::kSharedRef };
		}
		if (auto v = SharedActorFix(a_actor, true)) {
			return { v, ActorSource::kSharedBase };
		}
		return {};
	}

	std::vector<RE::FormID> ActorsSetOn()
	{
		std::set<RE::FormID> ids;
		{
			std::scoped_lock l(g_selLock);
			for (auto& [id, on] : g_actorFix) {
				if (on) {
					ids.insert(id);
				}
			}
		}
		bool anyShared;
		{
			std::scoped_lock l(g_ovLock);
			anyShared = !g_sharedActorRefs.empty() || !g_sharedActorBases.empty();
		}
		if (anyShared) {
			if (auto pl = RE::ProcessLists::GetSingleton()) {
				for (auto* list : { &pl->highActorHandles, &pl->middleHighActorHandles }) {
					for (auto& h : *list) {
						if (auto a = h.get(); a && !a->IsPlayerRef()) {
							if (auto r = ResolveActorFix(a.get()); r.on && *r.on) {
								ids.insert(a->GetFormID());
							}
						}
					}
				}
			}
		}
		return { ids.begin(), ids.end() };
	}

	bool IsSelected(RE::FormID a_id)
	{
		auto* a = RE::TESForm::LookupByID<RE::Actor>(a_id);
		if (!a) {
			auto v = SaveActorFix(a_id);
			return v && *v;
		}
		auto r = ResolveActorFix(a);
		return r.on && *r.on;
	}

	void SetStatus(RE::FormID a_id, std::string a_text)
	{
		std::scoped_lock l(g_selLock);
		g_status[a_id] = std::move(a_text);
	}

	// Humanoid races carry ActorTypeNPC (Skyrim.esm 0x013794). Modded races and custom follower
	// races copy it from the vanilla race they are based on, so they are kept; creatures are not.
	bool IsHumanoid(RE::Actor* a_actor)
	{
		auto* race = a_actor->GetRace();
		if (!race) {
			return false;
		}
		static auto* kw = RE::TESForm::LookupByID<RE::BGSKeyword>(0x00013794);
		return kw ? race->HasKeyword(kw) : race->HasKeywordString("ActorTypeNPC");
	}

	bool IsEligible(RE::Actor* a_actor, const Settings& a_cfg)
	{
		if (!a_actor) {
			return false;
		}
		if (a_actor->IsPlayerRef()) {
			return a_cfg.includePlayer;
		}
		if (a_cfg.mode == 0) {
			return false;  // player only: actor settings are kept but not used
		}
		if (auto r = ResolveActorFix(a_actor); r.on) {
			return *r.on;  // set on or off for this actor (this save, or shared)
		}
		return a_cfg.mode == 2 && IsHumanoid(a_actor);  // animals and creatures wear no armor
	}

	void SetFixEnabled(bool a_on, bool a_announce)
	{
		if (g_fixEnabled.exchange(a_on) == a_on) {
			return;
		}
		{
			std::scoped_lock l(g_ovLock);
			WriteSharedLocked();
		}
		logger::info("Fix switched {} globally", a_on ? "on" : "off");
		if (a_announce) {
			RE::SendHUDMessage::ShowHUDMessage(a_on ? "Dynamic Clipping Fix: on" : "Dynamic Clipping Fix: off (pieces given their own settings still fixed)");
		}
		ApplyModeChange();
	}

	namespace Menu
	{

		char bodyBuf[512]{};
		char ignoreBuf[512]{};
		char slotBuf[128]{};
		char physBuf[512]{};
		char surfBuf[512]{};
		char genKwBuf[512]{};
		char genNameBuf[512]{};
		bool buffersLoaded = false;

		// DirectInput scan code -> key name for the menu
		std::string KeyName(int a_code)
		{
			static const std::map<int, const char*> names{ { 0x01, "Esc" }, { 0x0E, "Backspace" }, { 0x0F, "Tab" }, { 0x1C, "Enter" }, { 0x1D, "Left Ctrl" },
				{ 0x2A, "Left Shift" }, { 0x36, "Right Shift" }, { 0x38, "Left Alt" }, { 0x39, "Space" }, { 0x3A, "Caps Lock" }, { 0x3B, "F1" }, { 0x3C, "F2" },
				{ 0x3D, "F3" }, { 0x3E, "F4" }, { 0x3F, "F5" }, { 0x40, "F6" }, { 0x41, "F7" }, { 0x42, "F8" }, { 0x43, "F9" }, { 0x44, "F10" }, { 0x57, "F11" },
				{ 0x58, "F12" }, { 0x45, "Num Lock" }, { 0x46, "Scroll Lock" }, { 0x47, "Num 7" }, { 0x48, "Num 8" }, { 0x49, "Num 9" }, { 0x4A, "Num -" },
				{ 0x4B, "Num 4" }, { 0x4C, "Num 5" }, { 0x4D, "Num 6" }, { 0x4E, "Num +" }, { 0x4F, "Num 1" }, { 0x50, "Num 2" }, { 0x51, "Num 3" },
				{ 0x52, "Num 0" }, { 0x53, "Num ." }, { 0x9C, "Num Enter" }, { 0x9D, "Right Ctrl" }, { 0xB5, "Num /" }, { 0xB8, "Right Alt" }, { 0xC7, "Home" },
				{ 0xC8, "Up" }, { 0xC9, "Page Up" }, { 0xCB, "Left" }, { 0xCD, "Right" }, { 0xCF, "End" }, { 0xD0, "Down" }, { 0xD1, "Page Down" },
				{ 0xD2, "Insert" }, { 0xD3, "Delete" }, { 0x29, "`" }, { 0x0C, "-" }, { 0x0D, "=" }, { 0x1A, "[" }, { 0x1B, "]" }, { 0x27, ";" }, { 0x28, "'" },
				{ 0x2B, "\\" }, { 0x33, "," }, { 0x34, "." }, { 0x35, "/" } };
			if (a_code == 0) {
				return I18n::T("Unbound");
			}
			if (auto it = names.find(a_code); it != names.end()) {
				return it->second;
			}
			static const char* row1 = "1234567890";
			if (a_code >= 0x02 && a_code <= 0x0B) {
				return std::string(1, row1[a_code - 0x02]);
			}
			static const std::map<int, char> letters{ { 0x10, 'Q' }, { 0x11, 'W' }, { 0x12, 'E' }, { 0x13, 'R' }, { 0x14, 'T' }, { 0x15, 'Y' }, { 0x16, 'U' },
				{ 0x17, 'I' }, { 0x18, 'O' }, { 0x19, 'P' }, { 0x1E, 'A' }, { 0x1F, 'S' }, { 0x20, 'D' }, { 0x21, 'F' }, { 0x22, 'G' }, { 0x23, 'H' }, { 0x24, 'J' },
				{ 0x25, 'K' }, { 0x26, 'L' }, { 0x2C, 'Z' }, { 0x2D, 'X' }, { 0x2E, 'C' }, { 0x2F, 'V' }, { 0x30, 'B' }, { 0x31, 'N' }, { 0x32, 'M' } };
			if (auto it = letters.find(a_code); it != letters.end()) {
				return std::string(1, it->second);
			}
			return std::format("0x{:02X}", a_code);
		}

		// "Key: F8  [Set key] [Unbind]"; a_which: 1 actor toggle key, 2 global on/off key
		void KeyRow(const char* a_label, int a_which, int a_code, const char* a_tip)
		{
			using namespace ImGuiMCP;
			PushID(a_which);
			const bool waiting = g_keyCapture.load() == a_which;
			Text("%s: %s", a_label, waiting ? I18n::T("press a key... (Esc cancels)") : KeyName(a_code).c_str());
			if (IsItemHovered()) {
				SetTooltip("%s", a_tip);
			}
			SameLine();
			if (Button(I18n::L(waiting ? "Cancel" : "Set key").c_str())) {
				g_keyCapture = waiting ? 0 : a_which;
			}
			SameLine();
			if (a_code == 0) {
				BeginDisabled();
			}
			if (Button(I18n::L("Unbind").c_str())) {
				{
					std::scoped_lock l(g_cfgLock);
					(a_which == 1 ? g_cfg.hotkey : g_cfg.globalHotkey) = 0;
				}
				IniSet(a_which == 1 ? "Hotkey" : "GlobalToggleHotkey", "0x00");
				if (waiting) {
					g_keyCapture = 0;
				}
			}
			if (a_code == 0) {
				EndDisabled();
			}
			PopID();
		}

		// Status lines come from the processing code in English; shown in the menu language.
		std::string StatusText(const std::string& a_status)
		{
			static const std::regex counts(R"(^(\d+) body triangles hidden, (\d+) vertices pushed out \((\d+) shapes(?:, (\d+) failed - see log)?\)$)");
			std::smatch             m;
			if (std::regex_match(a_status, m, counts)) {
				auto text = I18n::F("{} body triangles hidden, {} vertices pushed out ({} shapes)", m[1].str(), m[2].str(), m[3].str());
				if (m[4].matched) {
					text += " " + I18n::F("({} failed - see log)", m[4].str());
				}
				return text;
			}
			return I18n::T(a_status);
		}

		// Language list at the top of the settings page; takes effect at once and is saved right away.
		void LanguagePicker()
		{
			using namespace ImGuiMCP;
			static bool wasOpen = false;
			auto        langs = I18n::Languages();
			const auto  cur = I18n::Current();
			std::string shown = "English";
			for (auto& l : langs) {
				if (l.code == cur) {
					shown = l.name;
				}
			}
			SetNextItemWidth(220.0f);
			const bool open = BeginCombo(I18n::L("Language").c_str(), shown.c_str());
			if (open && !wasOpen) {
				I18n::Rescan();  // pick up translation files added or edited since the last look
				langs = I18n::Languages();
				Listing::stale = true;  // an edited file of the current language shows at once
			}
			wasOpen = open;
			if (open) {
				for (auto& l : langs) {
					if (Selectable(l.name.c_str(), l.code == cur) && l.code != cur) {
						I18n::Select(l.code);
						{
							std::scoped_lock lk(g_cfgLock);
							g_cfg.language = l.code;
						}
						IniSet("Language", l.code);
						Listing::stale = true;  // rebuild the Equipped armor texts in the new language
					}
				}
				EndCombo();
			}
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Language of this mod's menus. Every .json file in\nData/SKSE/Plugins/Translations/DynamicClippingFix is listed; the folder is read again\neach time this list is opened. The section names in the menu list change after restarting the game."));
			}
		}

		void __stdcall Render()
		{
			using namespace ImGuiMCP;
			if (!buffersLoaded) {
				std::scoped_lock l(g_cfgLock);
				strncpy_s(bodyBuf, g_cfg.bodyNames.c_str(), _TRUNCATE);
				strncpy_s(ignoreBuf, g_cfg.ignoreNames.c_str(), _TRUNCATE);
				strncpy_s(slotBuf, g_cfg.excludeSlots.c_str(), _TRUNCATE);
				strncpy_s(physBuf, g_cfg.dynamicBones.c_str(), _TRUNCATE);
				strncpy_s(surfBuf, g_cfg.notSurfaceNames.c_str(), _TRUNCATE);
				strncpy_s(genKwBuf, g_cfg.genitalKeywords.c_str(), _TRUNCATE);
				strncpy_s(genNameBuf, g_cfg.genitalNames.c_str(), _TRUNCATE);
				buffersLoaded = true;
			}
			const Settings before = CopySettings();
			Settings       s = before;
			bool           changed = false;

			Text("Dynamic Clipping Fix %s", kVersionText);
			LanguagePicker();
			Separator();

			{
				bool on = g_fixEnabled.load();
				if (Checkbox(I18n::L("Fix enabled").c_str(), &on)) {
					SKSE::GetTaskInterface()->AddTask([on]() { SetFixEnabled(on, false); });
				}
				if (IsItemHovered()) {
					SetTooltip("%s", I18n::T("Switches the whole fix on or off, at any time. Off: shapes in Auto mode are left alone.\n"
							   "Pieces and shapes given their own mode, or switched on, on the Equipped armor page\n"
							   "(in this save or in the shared file) are still fixed. Stored in the shared file, so it applies to every save."));
				}
				if (!on) {
					SameLine();
					TextDisabled("%s", I18n::T("(only pieces and shapes given their own settings are fixed)"));
				}
				KeyRow(I18n::T("On/off key"), 2, before.globalHotkey,
					I18n::T("Switches the fix on and off in game. Unbound: only the checkbox above switches it."));
			}
			Separator();

			changed |= Checkbox(I18n::L("Hide the body under pieces (culling)").c_str(), &s.cullEnabled);
			changed |= Checkbox(I18n::L("Push pieces out of the body").c_str(), &s.inflateEnabled);
			Text("%s", I18n::T("Outfit shapes in Auto mode (all slots)"));
			changed |= RadioButton(I18n::L("Hide the body under them").c_str(), &s.torsoMode, 0);
			SameLine();
			changed |= RadioButton(I18n::L("Push them out").c_str(), &s.torsoMode, 1);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Auto shapes follow one of the two: they hide the body, or they are pushed out.\nIn hide mode, see-through shapes are pushed out instead (option below).\nShapes set to Hide/Push/Off on the Equipped armor page keep their own mode."));
			}
			Spacing();

			Text("%s", I18n::T("Who is affected"));
			changed |= RadioButton(I18n::L("Player only").c_str(), &s.mode, 0);
			SameLine();
			changed |= RadioButton(I18n::L("Player + selected actors").c_str(), &s.mode, 1);
			SameLine();
			changed |= RadioButton(I18n::L("All nearby actors").c_str(), &s.mode, 2);
			changed |= Checkbox(I18n::L("Redo shapes other mods rebuild (body morph updates)").c_str(), &s.watchRebuilds);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Checked right after RaceMenu body morph updates (OBody and other morph mods),\nequipping, closing inventory-type menus and 3D updates.\nOnly rebuilt shapes are redone; unchanged results come from a cache."));
			}
			if (s.watchRebuilds) {
				changed |= SliderFloat(I18n::L("Check for silent rewrites every (s)").c_str(), &s.periodicCheck, 0.0f, 10.0f, "%.1f");
				if (IsItemHovered()) {
					SetTooltip("%s", I18n::T("Every this many seconds, the shapes this mod changed are checked for vertex rewrites that came\n"
							   "without any notice (e.g. RaceMenu versions without the shape callback updating body morphs in place).\n"
							   "A lost push is put back at once. Only a few sampled vertices are read. 0 = off."));
				}
			}
			changed |= Checkbox(I18n::L("Update after body morph changes").c_str(), &s.morphRefresh);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Recomputes culling and push for the new body shape once morph updates\n(OBody, RaceMenu sliders, other morph mods) have stopped for the delay below.\nSkipped when the morph values did not actually change."));
			}
			if (s.morphRefresh) {
				changed |= SliderFloat(I18n::L("Delay after the last morph update (s)").c_str(), &s.morphDelay, 0.2f, 5.0f, "%.1f");
			}
			changed |= SliderFloat(I18n::L("Refresh after loading a save (s)").c_str(), &s.postLoadDelay, 0.0f, 30.0f, "%.1f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Once per loaded save, everyone handled is fully redone this many seconds after loading,\n"
						   "after body morphs and late equipment have settled. 0 = off."));
			}
			changed |= Checkbox(I18n::L("Include the player").c_str(), &s.includePlayer);
			KeyRow(I18n::T("Actor toggle key"), 1, before.hotkey,
				I18n::T("Switches the actor under the crosshair between handled and not handled, in this save.\nUnbound: use the Nearby actors page instead."));
			Spacing();

			Text("%s", I18n::T("Culling"));
			changed |= SliderFloat(I18n::L("Cover distance").c_str(), &s.coverDistance, 0.5f, 10.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("How far a piece may sit from the body and still hide it."));
			}
			changed |= SliderFloat(I18n::L("Arms and legs cover distance").c_str(), &s.limbCoverDistance, 0.1f, 10.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Arms and legs are only hidden where a piece sits closer than this\n(bracers, pauldrons, boot tops often stand off the skin)."));
			}
			changed |= SliderFloat(I18n::L("Edge margin").c_str(), &s.cullMargin, 0.0f, 10.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Body kept visible inside a piece's edges."));
			}
			changed |= SliderFloat(I18n::L("Extra margin per unit of gap").c_str(), &s.gapMargin, 0.0f, 5.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("More body kept near edges where the piece stands off the skin,\nso you cannot look under the edge into a hole. 1 = one unit of margin per unit of gap."));
			}
			Spacing();

			Text("%s", I18n::T("Inflation"));
			Text("%s", I18n::T("Push style"));
			changed |= RadioButton(I18n::L("Follow the body").c_str(), &s.pushStyle, 0);
			SameLine();
			changed |= RadioButton(I18n::L("Even").c_str(), &s.pushStyle, 1);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Even: the piece moves along its own surface in wide, gentle slopes - no spikes\nin tight areas like the crotch, but a larger area moves a little.\nFollow the body: tighter fit, can crease in concave areas."));
			}
			changed |= SliderFloat(I18n::L("Clearance").c_str(), &s.clearance, 0.0f, 2.0f, "%.2f");
			changed |= SliderFloat(I18n::L("Search distance").c_str(), &s.inflateSearch, 0.5f, 10.0f, "%.2f");
			changed |= SliderFloat(I18n::L("Smoothing radius").c_str(), &s.smoothRadius, 0.0f, 10.0f, "%.2f");
			changed |= SliderFloat(I18n::L("Maximum push").c_str(), &s.maxPush, 0.0f, 10.0f, "%.2f");
			changed |= SliderFloat(I18n::L("Maximum depth").c_str(), &s.maxDepth, 0.1f, 10.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Body sitting deeper inside a piece than this is left alone:\nreal clipping is shallow, deeper overlap is usually by design."));
			}
			changed |= Checkbox(I18n::L("See-through shapes are pushed out instead of hiding the body (Auto)").c_str(), &s.alphaPush);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Shapes with alpha blending/testing or material alpha below 1.0 (lace, mesh, sheer fabric)\nnever hide the body in Auto mode: they are pushed out instead, so the body stays visible under them.\nOff: they hide the body like other shapes. A shape set to Hide body on the Equipped armor page always hides it."));
			}
			changed |= Checkbox(I18n::L("Only push away from body parts on the same bones").c_str(), &s.matchBones);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Stops arm pieces being pushed away from the chest, boot tops from the belly, and so on."));
			}
			changed |= Checkbox(I18n::L("Close the openings left by body shapes never pushed against").c_str(), &s.fillBodyHoles);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("The body has an opening where its genital and anus shapes sit. Without them, pieces near it\n"
						   "can be pushed into the hole (spikes and flaps at the crotch). A flat lid across the opening is used\n"
						   "as body surface for pushing only - it is never shown and never hides anything."));
			}
			Spacing();

			Text("%s", I18n::T("Bone weights (animation clipping)"));
			changed |= Checkbox(I18n::L("Match armor bone weights to the body").c_str(), &s.weightMatch);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Piece vertices close to the body take the body's bone weights there, so the piece moves with\n"
						   "the body in animations instead of drifting into it. Applies to pieces that hide the body and to pieces\n"
						   "pushed out. Only bones both use are matched; physics bones and the piece's own bones keep its weights.\n"
						   "Can be switched on or off per piece and per shape on the Equipped armor page."));
			}
			if (!s.weightMatch) {
				SameLine();
				TextDisabled("%s", I18n::T("(pieces and shapes set to On on the Equipped armor page still use it)"));
			}
			changed |= SliderFloat(I18n::L("Full match within").c_str(), &s.weightDistance, 0.0f, 5.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Piece vertices this close to the body take the body's weights completely."));
			}
			changed |= SliderFloat(I18n::L("Fade out over").c_str(), &s.weightFade, 0.0f, 5.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Further out, the match fades to the piece's own weights over this distance."));
			}
			changed |= SliderFloat(I18n::L("Leave alone where the body uses other bones (share)").c_str(), &s.weightMaxLost, 0.0f, 1.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Vertices are left as they are where more than this share of the body's weight is on bones\n"
						   "the piece does not have (or on physics bones): a partial copy would move differently from the body."));
			}
			InputText(I18n::L("Physics bones (never matched)").c_str(), physBuf, sizeof(physBuf));
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Bone names (comma separated, partial and case-insensitive) driven by physics.\n"
						   "The piece's weights on them are kept, and vertices mostly on them are left alone."));
			}
			s.dynamicBones = physBuf;
			changed |= s.dynamicBones != before.dynamicBones;
			changed |= Checkbox(I18n::L("Body weights for the pushed crotch area").c_str(), &s.crotchWeights);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Pushed vertices of a piece in the crotch area take the body's bone weights there, even when\n"
						   "bone weight matching is off. The push then keeps its direction in poses with the legs apart,\n"
						   "instead of folding where the piece follows each thigh separately.\n"
						   "The area stops following the piece's own genital physics bones."));
			}
			Spacing();

			Text("%s", I18n::T("Hands and feet"));
			changed |= Checkbox(I18n::L("Separate limits for hands and feet").c_str(), &s.handsFeetSeparate);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Piece vertices weighted mostly to hand, finger, foot or toe bones\n(rings, glove fingers, toe caps) use the values below."));
			}
			if (s.handsFeetSeparate) {
				changed |= SliderFloat(I18n::L("Hands/feet clearance").c_str(), &s.hfClearance, 0.0f, 2.0f, "%.2f");
				changed |= SliderFloat(I18n::L("Hands/feet maximum push").c_str(), &s.hfMaxPush, 0.0f, 5.0f, "%.2f");
				if (IsItemHovered()) {
					SetTooltip("%s", I18n::T("0 = never push hand and foot parts."));
				}
				changed |= SliderFloat(I18n::L("Hands/feet maximum depth").c_str(), &s.hfMaxDepth, 0.1f, 5.0f, "%.2f");
			}
			Spacing();

			Text("%s", I18n::T("Shape names (comma separated, partial and case-insensitive)"));
			InputText(I18n::L("Body shapes").c_str(), bodyBuf, sizeof(bodyBuf));
			InputText(I18n::L("Body shapes never pushed against").c_str(), surfBuf, sizeof(surfBuf));
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Body shapes that pieces are never pushed out of and never take bone weights from\n"
						   "(genital and anus shapes of 3BA and BHUNP, which make panties bulge or explode).\n"
						   "They are still hidden under pieces that cover them, like the rest of the body."));
			}
			s.notSurfaceNames = surfBuf;
			InputText(I18n::L("Off in Auto mode").c_str(), ignoreBuf, sizeof(ignoreBuf));
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Shapes in Auto mode that are left alone (hair, capes, collars, ...).\nBody parts with these names are skipped entirely."));
			}
			s.bodyNames = bodyBuf;
			InputText(I18n::L("Off in Auto mode: slots").c_str(), slotBuf, sizeof(slotBuf));
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Equipment slots (30-61, comma separated) whose items are left alone in Auto mode.\nDefault 35, 36, 42: amulets, rings, circlets. Items that also use slot 32 are not excluded."));
			}
			s.ignoreNames = ignoreBuf;
			s.excludeSlots = slotBuf;
			Spacing();
			Text("%s", I18n::T("Genital addons (Schlongs of Skyrim, The New Gentleman)"));
			InputText(I18n::L("Genital addons: armor keywords").c_str(), genKwBuf, sizeof(genKwBuf));
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Keyword EditorIDs (comma separated, exact, not case-sensitive). Items with one of them are genital addons:\n"
						   "never changed and never used as body surface, whatever their settings say.\n"
						   "Also found without keywords: Schlongs of Skyrim's genital armor list, and The New Gentleman's addons in the skin (slot 52)."));
			}
			InputText(I18n::L("Genital addons: shape names").c_str(), genNameBuf, sizeof(genNameBuf));
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Shape names (comma separated, partial, not case-sensitive) treated as genital addons in any item."));
			}
			changed |= Checkbox(I18n::L("Use genital addons as body surface").c_str(), &s.genitalSurface);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Off (default): pieces are never pushed off a genital addon and never take bone weights from it.\n"
						   "On: its skin shapes count as body, so nearby pieces are pushed off it (in its rest pose).\nIt is never changed either way."));
			}
			s.genitalKeywords = genKwBuf;
			s.genitalNames = genNameBuf;
			changed |= s.bodyNames != before.bodyNames || s.ignoreNames != before.ignoreNames || s.notSurfaceNames != before.notSurfaceNames ||
			           s.excludeSlots != before.excludeSlots || s.genitalKeywords != before.genitalKeywords || s.genitalNames != before.genitalNames;

			s.hotkey = before.hotkey;            // keys are set by their buttons
			s.globalHotkey = before.globalHotkey;
			if (changed) {
				std::scoped_lock l(g_cfgLock);
				s.hotkey = g_cfg.hotkey;  // set by their own buttons (or a key press) meanwhile
				s.globalHotkey = g_cfg.globalHotkey;
				s.nearbyRadius = g_cfg.nearbyRadius;
				g_cfg = s;
			}
			Spacing();
			if (Button(I18n::L("Save and apply").c_str())) {
				SaveSettings();
				ReapplyAll();
			}
			SameLine();
			if (Button(I18n::L("Reapply now").c_str())) {
				ReapplyAll();
			}

			Separator();
			Text("%s", I18n::T("Actors set in this save"));
			std::map<RE::FormID, bool>        sel;
			std::map<RE::FormID, std::string> status;
			{
				std::scoped_lock l(g_selLock);
				sel = g_actorFix;
				status = g_status;
			}
			if (sel.empty()) {
				TextWrapped("%s", I18n::T("None. Use the Nearby actors page, or aim at an actor and press the actor toggle key."));
			}
			for (auto& [id, on] : sel) {
				auto        form = RE::TESForm::LookupByID<RE::Actor>(id);
				std::string label = std::format("{} [{:08X}]", form ? form->GetDisplayFullName() : I18n::T("(not loaded)"), id);
				PushID(static_cast<int>(id));
				if (Button(I18n::L("Remove").c_str())) {
					SetSaveActorFix(id, std::nullopt);
					SKSE::GetTaskInterface()->AddTask([id]() { Schedule(id, 0, true); });
				}
				SameLine();
				auto st = status.find(id);
				Text("%s  [%s]  -  %s", label.c_str(), I18n::T(on ? "On" : "Off"), StatusText(st != status.end() ? st->second : "waiting").c_str());
				PopID();
			}
			Separator();
			auto pst = status.find(0x14);
			Text("%s", I18n::F("Player: {}", StatusText(pst != status.end() ? pst->second : "waiting")).c_str());
		}
	}

	void RegisterMenu()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			logger::info("SKSE Menu Framework not installed - settings only in DynamicClippingFix.ini");
			return;
		}
		SKSEMenuFramework::SetSection("Dynamic Clipping Fix");
		// the framework keeps these names, so they follow the language chosen at startup
		SKSEMenuFramework::AddSectionItem(I18n::T("Settings"), Menu::Render);
		SKSEMenuFramework::AddSectionItem(I18n::T("Equipped armor"), Menu::RenderArmor);
		SKSEMenuFramework::AddSectionItem(I18n::T("Nearby actors"), Menu::RenderNearby);
		Paint::g_window = SKSEMenuFramework::AddWindow(Paint::Window, true);
		logger::info("Menu registered");
	}

	// ---------------------------------------------------------------- plugin

	std::atomic<std::uint32_t> g_loadGen{ 0 };

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostPostLoad:
			Skee::Install();
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			{
				LoadShared();
				Highlight::Init();
				I18n::Load();
				I18n::Select(CopySettings().language);
				RegisterMenu();
				if (auto src = RE::ScriptEventSourceHolder::GetSingleton()) {
					src->AddEventSink<RE::TESEquipEvent>(Events::Get());
					src->AddEventSink<RE::TESObjectLoadedEvent>(Events::Get());
				}
				if (auto input = RE::BSInputDeviceManager::GetSingleton()) {
					input->AddEventSink(Events::Get());
				}
				if (auto ui = RE::UI::GetSingleton()) {
					ui->AddEventSink<RE::MenuOpenCloseEvent>(Events::Get());
				}
				if (auto mods = SKSE::GetModCallbackEventSource()) {
					mods->AddEventSink(Events::Get());
				}
				if (auto nodes = SKSE::GetNiNodeUpdateEventSource()) {
					nodes->AddEventSink(Events::Get());
				}
				g_running = true;
				std::thread(SchedulerLoop).detach();
				break;
			}
		case SKSE::MessagingInterface::kPreLoadGame:
			Highlight::Clear();  // glow boxes are never carried into another save
			Paint::g_poseReset = true;  // painter pose belongs to this session only
			ClearScheduled();
			SKSE::GetTaskInterface()->AddTask([]() {
				for (auto& [id, st] : g_states) {
					SetTracked(id, false);
					for (auto& m : st.mods) {
						BuryMod(m);
					}
				}
				g_states.clear();
				g_loggedShapes.clear();
			});
			break;
		case SKSE::MessagingInterface::kSaveGame:
			// glows use an effect shader that exists only in memory: none is written into the save
			Highlight::StopAll();
			SKSE::GetTaskInterface()->AddTask([]() {
				RE::FormID id;
				{
					std::scoped_lock l(Listing::lock);
					id = Listing::actor;
				}
				Listing::Build(id);  // puts the checked glows back after saving
			});
			break;
		case SKSE::MessagingInterface::kNewGame:
			Highlight::Clear();
			Paint::g_poseReset = true;
			Schedule(0x14, 2000);
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			Highlight::Clear();  // also removes any glow a save made by an earlier build brought back
			Schedule(0x14, 2000);
			{
				// One full redo a few seconds in, after body morphs and late equipment have settled.
				const auto gen = ++g_loadGen;
				const auto delay = CopySettings().postLoadDelay;
				if (delay > 0.0f) {
					std::thread([gen, delay]() {
						std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(delay * 1000.0f)));
						if (gen == g_loadGen && g_running) {
							logger::info("Post-load check ({:.1f} s): refreshing all actors once", delay);
							ApplyModeChange();
						}
					}).detach();
				}
			}
			break;
		default:
			break;
		}
	}

	void InitLog()
	{
		auto dir = logger::log_directory();
		if (!dir) {
			return;
		}
		*dir /= "DynamicClippingFix.log";
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(dir->string(), true);
		auto log = std::make_shared<spdlog::logger>("global", std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
	}
}

using namespace DCF;

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, false);
	InitLog();
	LoadSettings();
	logger::info("Dynamic Clipping Fix {} loaded (ini: {})", kVersionText, g_iniPath.string());
	if (auto ser = SKSE::GetSerializationInterface()) {
		ser->SetUniqueID(kCosaveID);
		ser->SetSaveCallback(OnSave);
		ser->SetLoadCallback(OnLoad);
		ser->SetRevertCallback(OnRevert);
	}
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
