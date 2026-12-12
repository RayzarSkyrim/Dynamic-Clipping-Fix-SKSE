// Dynamic Clipping Fix 1.0.0 (release)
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
	.Version = REL::Version{ 1, 0, 0, 0 },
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
		g_cfg.hotkey = std::clamp(i("Hotkey", d.hotkey), 0, 255);
		g_cfg.bodyNames = IniGet("BodyShapeNames", d.bodyNames);
		g_cfg.ignoreNames = IniGet("IgnoreShapeNames", d.ignoreNames);
		g_cfg.excludeSlots = IniGet("ExcludeSlots", d.excludeSlots);
		g_cfg.limbCoverDistance = std::clamp(f("LimbCoverDistance", d.limbCoverDistance), 0.1f, 10.0f);
		g_cfg.gapMargin = std::clamp(f("GapMarginFactor", d.gapMargin), 0.0f, 10.0f);
		g_cfg.pushStyle = std::clamp(i("PushStyle", d.pushStyle), 0, 1);
		g_cfg.highlightColor = IniGet("HighlightColor", d.highlightColor);
		g_cfg.highlightSource = IniGet("HighlightShaderSource", d.highlightSource);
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
		IniSet("Hotkey", std::format("0x{:02X}", s.hotkey));
		IniSet("BodyShapeNames", s.bodyNames);
		WritePrivateProfileStringA("Settings", "InflateShapeNames", nullptr, g_iniPath.string().c_str());  // removed setting
		IniSet("IgnoreShapeNames", s.ignoreNames);
		IniSet("ExcludeSlots", s.excludeSlots);
		IniSet("LimbCoverDistance", std::format("{:.2f}", s.limbCoverDistance));
		IniSet("GapMarginFactor", std::format("{:.2f}", s.gapMargin));
		IniSet("PushStyle", std::to_string(s.pushStyle));
		IniSet("HighlightColor", s.highlightColor);
		IniSet("HighlightShaderSource", s.highlightSource);
	}

	Settings CopySettings()
	{
		std::scoped_lock l(g_cfgLock);
		return g_cfg;
	}

	// ---------------------------------------------------------------- selected actors

	std::mutex                   g_selLock;
	std::set<RE::FormID>         g_selected;
	std::map<RE::FormID, std::string> g_status;  // per-actor summary for the menu

	bool IsSelected(RE::FormID a_id)
	{
		std::scoped_lock l(g_selLock);
		return g_selected.contains(a_id);
	}

	void SetStatus(RE::FormID a_id, std::string a_text)
	{
		std::scoped_lock l(g_selLock);
		g_status[a_id] = std::move(a_text);
	}

	bool IsEligible(RE::Actor* a_actor, const Settings& a_cfg)
	{
		if (!a_actor) {
			return false;
		}
		if (a_actor->IsPlayerRef()) {
			return a_cfg.includePlayer;
		}
		switch (a_cfg.mode) {
		case 0:
			return false;
		case 1:
			return IsSelected(a_actor->GetFormID());
		default:
			return true;
		}
	}

	namespace Menu
	{

		char bodyBuf[512]{};
		char ignoreBuf[512]{};
		char slotBuf[128]{};
		bool buffersLoaded = false;

		void __stdcall Render()
		{
			using namespace ImGuiMCP;
			if (!buffersLoaded) {
				std::scoped_lock l(g_cfgLock);
				strncpy_s(bodyBuf, g_cfg.bodyNames.c_str(), _TRUNCATE);
				strncpy_s(ignoreBuf, g_cfg.ignoreNames.c_str(), _TRUNCATE);
				strncpy_s(slotBuf, g_cfg.excludeSlots.c_str(), _TRUNCATE);
				buffersLoaded = true;
			}
			const Settings before = CopySettings();
			Settings       s = before;
			bool           changed = false;

			Text("Dynamic Clipping Fix %s", kVersionText);
			Separator();

			changed |= Checkbox("Hide the body under pieces (culling)", &s.cullEnabled);
			changed |= Checkbox("Push pieces out of the body", &s.inflateEnabled);
			Text("Outfit shapes in Auto mode (all slots)");
			changed |= RadioButton("Hide the body under them", &s.torsoMode, 0);
			SameLine();
			changed |= RadioButton("Push them out", &s.torsoMode, 1);
			if (IsItemHovered()) {
				SetTooltip("Auto shapes follow one of the two: they hide the body, or they are pushed out.\nIn hide mode, see-through shapes are pushed out instead (option below).\nShapes set to Hide/Push/Off on the Equipped armor page keep their own mode.");
			}
			Spacing();

			Text("Who is affected");
			changed |= RadioButton("Player only", &s.mode, 0);
			SameLine();
			changed |= RadioButton("Player + selected actors", &s.mode, 1);
			SameLine();
			changed |= RadioButton("All nearby actors", &s.mode, 2);
			changed |= Checkbox("Redo shapes other mods rebuild (body morph updates)", &s.watchRebuilds);
			if (IsItemHovered()) {
				SetTooltip("Checked right after RaceMenu body morph updates (OBody and other morph mods),\nequipping, closing inventory-type menus and 3D updates.\nOnly rebuilt shapes are redone; unchanged results come from a cache.");
			}
			changed |= Checkbox("Update after body morph changes", &s.morphRefresh);
			if (IsItemHovered()) {
				SetTooltip("Recomputes culling and push for the new body shape once morph updates\n(OBody, RaceMenu sliders, other morph mods) have stopped for the delay below.\nSkipped when the morph values did not actually change.");
			}
			if (s.morphRefresh) {
				changed |= SliderFloat("Delay after the last morph update (s)", &s.morphDelay, 0.2f, 5.0f, "%.1f");
			}
			changed |= SliderFloat("Refresh after loading a save (s)", &s.postLoadDelay, 0.0f, 30.0f, "%.1f");
			if (IsItemHovered()) {
				SetTooltip("Once per loaded save, everyone handled is fully redone this many seconds after loading,\n"
						   "after body morphs and late equipment have settled. 0 = off.");
			}
			changed |= Checkbox("Include the player", &s.includePlayer);
			changed |= InputInt("Toggle key (DirectInput code)", &s.hotkey);
			if (IsItemHovered()) {
				SetTooltip("Toggles the actor under the crosshair. 66 = F8.");
			}
			Spacing();

			Text("Culling");
			changed |= SliderFloat("Cover distance", &s.coverDistance, 0.5f, 10.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("How far a piece may sit from the body and still hide it.");
			}
			changed |= SliderFloat("Arms and legs cover distance", &s.limbCoverDistance, 0.1f, 10.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("Arms and legs are only hidden where a piece sits closer than this\n(bracers, pauldrons, boot tops often stand off the skin).");
			}
			changed |= SliderFloat("Edge margin", &s.cullMargin, 0.0f, 10.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("Body kept visible inside a piece's edges.");
			}
			changed |= SliderFloat("Extra margin per unit of gap", &s.gapMargin, 0.0f, 5.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("More body kept near edges where the piece stands off the skin,\nso you cannot look under the edge into a hole. 1 = one unit of margin per unit of gap.");
			}
			Spacing();

			Text("Inflation");
			Text("Push style");
			changed |= RadioButton("Follow the body", &s.pushStyle, 0);
			SameLine();
			changed |= RadioButton("Even", &s.pushStyle, 1);
			if (IsItemHovered()) {
				SetTooltip("Even: the piece moves along its own surface in wide, gentle slopes - no spikes\nin tight areas like the crotch, but a larger area moves a little.\nFollow the body: tighter fit, can crease in concave areas.");
			}
			changed |= SliderFloat("Clearance", &s.clearance, 0.0f, 2.0f, "%.2f");
			changed |= SliderFloat("Search distance", &s.inflateSearch, 0.5f, 10.0f, "%.2f");
			changed |= SliderFloat("Smoothing radius", &s.smoothRadius, 0.0f, 10.0f, "%.2f");
			changed |= SliderFloat("Maximum push", &s.maxPush, 0.0f, 10.0f, "%.2f");
			changed |= SliderFloat("Maximum depth", &s.maxDepth, 0.1f, 10.0f, "%.2f");
			if (IsItemHovered()) {
				SetTooltip("Body sitting deeper inside a piece than this is left alone:\nreal clipping is shallow, deeper overlap is usually by design.");
			}
			changed |= Checkbox("See-through shapes are pushed out instead of hiding the body (Auto)", &s.alphaPush);
			if (IsItemHovered()) {
				SetTooltip("Shapes with alpha blending/testing or material alpha below 1.0 (lace, mesh, sheer fabric)\nnever hide the body in Auto mode: they are pushed out instead, so the body stays visible under them.\nOff: they hide the body like other shapes. A shape set to Hide body on the Equipped armor page always hides it.");
			}
			changed |= Checkbox("Only push away from body parts on the same bones", &s.matchBones);
			if (IsItemHovered()) {
				SetTooltip("Stops arm pieces being pushed away from the chest, boot tops from the belly, and so on.");
			}
			Spacing();

			Text("Hands and feet");
			changed |= Checkbox("Separate limits for hands and feet", &s.handsFeetSeparate);
			if (IsItemHovered()) {
				SetTooltip("Piece vertices weighted mostly to hand, finger, foot or toe bones\n(rings, glove fingers, toe caps) use the values below.");
			}
			if (s.handsFeetSeparate) {
				changed |= SliderFloat("Hands/feet clearance", &s.hfClearance, 0.0f, 2.0f, "%.2f");
				changed |= SliderFloat("Hands/feet maximum push", &s.hfMaxPush, 0.0f, 5.0f, "%.2f");
				if (IsItemHovered()) {
					SetTooltip("0 = never push hand and foot parts.");
				}
				changed |= SliderFloat("Hands/feet maximum depth", &s.hfMaxDepth, 0.1f, 5.0f, "%.2f");
			}
			Spacing();

			Text("Shape names (comma separated, partial and case-insensitive)");
			InputText("Body shapes", bodyBuf, sizeof(bodyBuf));
			InputText("Off in Auto mode", ignoreBuf, sizeof(ignoreBuf));
			if (IsItemHovered()) {
				SetTooltip("Shapes in Auto mode that are left alone (hair, capes, collars, ...).\nBody parts with these names are skipped entirely.");
			}
			s.bodyNames = bodyBuf;
			InputText("Off in Auto mode: slots", slotBuf, sizeof(slotBuf));
			if (IsItemHovered()) {
				SetTooltip("Equipment slots (30-61, comma separated) whose items are left alone in Auto mode.\nDefault 35, 36, 42: amulets, rings, circlets. Items that also use slot 32 are not excluded.");
			}
			s.ignoreNames = ignoreBuf;
			s.excludeSlots = slotBuf;
			changed |= s.bodyNames != before.bodyNames || s.ignoreNames != before.ignoreNames ||
			           s.excludeSlots != before.excludeSlots;

			s.hotkey = std::clamp(s.hotkey, 0, 255);
			if (changed) {
				std::scoped_lock l(g_cfgLock);
				g_cfg = s;
			}
			Spacing();
			if (Button("Save and apply")) {
				SaveSettings();
				ReapplyAll();
			}
			SameLine();
			if (Button("Reapply now")) {
				ReapplyAll();
			}

			Separator();
			Text("Selected actors");
			std::vector<RE::FormID>                  sel;
			std::map<RE::FormID, std::string>        status;
			{
				std::scoped_lock l(g_selLock);
				sel.assign(g_selected.begin(), g_selected.end());
				status = g_status;
			}
			if (sel.empty()) {
				TextWrapped("None. Aim at an actor and press the toggle key.");
			}
			for (auto id : sel) {
				auto        form = RE::TESForm::LookupByID<RE::Actor>(id);
				std::string label = std::format("{} [{:08X}]", form ? form->GetDisplayFullName() : "(not loaded)", id);
				PushID(static_cast<int>(id));
				if (Button("Remove")) {
					{
						std::scoped_lock l(g_selLock);
						g_selected.erase(id);
					}
					SKSE::GetTaskInterface()->AddTask([id]() { Schedule(id, 0); });
				}
				SameLine();
				auto st = status.find(id);
				Text("%s  -  %s", label.c_str(), st != status.end() ? st->second.c_str() : "waiting");
				PopID();
			}
			Separator();
			auto pst = status.find(0x14);
			Text("Player: %s", pst != status.end() ? pst->second.c_str() : "waiting");
		}
	}

	void RegisterMenu()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			logger::info("SKSE Menu Framework not installed - settings only in DynamicClippingFix.ini");
			return;
		}
		SKSEMenuFramework::SetSection("Dynamic Clipping Fix");
		SKSEMenuFramework::AddSectionItem("Settings", Menu::Render);
		SKSEMenuFramework::AddSectionItem("Equipped armor", Menu::RenderArmor);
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
			SKSE::GetTaskInterface()->AddTask([]() {
				for (auto& [id, st] : g_states) {
					for (auto& m : st.mods) {
						BuryMod(m);
					}
				}
				g_states.clear();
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
