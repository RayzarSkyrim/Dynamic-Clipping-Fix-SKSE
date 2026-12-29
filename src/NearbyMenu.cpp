// Nearby actors page: scans once each time the page is opened (and on Rescan), lists the actors in
// range and lets the fix be switched on or off for each, in this save or in the shared file.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	namespace Nearby
	{

		struct Row
		{
			RE::FormID          id = 0;
			std::string         name;
			std::string         race;
			float               dist = 0.0f;
			bool                refShareable = false;
			bool                baseShareable = false;
			std::string         baseName;
			std::optional<bool> save, sharedRef, sharedBase;
			ActorSource         source = ActorSource::kDefault;
			bool                handled = false;
		};

		std::mutex                            lock;
		std::vector<Row>                      rows;
		float                                 scannedRadius = 0.0f;
		bool                                  scannedOnce = false;
		std::atomic<bool>                     scanning{ false };
		std::chrono::steady_clock::time_point lastRender{};

		// main thread
		void Fill(Row& a_row, RE::Actor* a_actor, const Settings& a_cfg)
		{
			a_row.refShareable = !ActorRefKey(a_actor).empty();
			a_row.baseShareable = !ActorBaseKey(a_actor).empty();
			auto* base = ActorBaseForm(a_actor);
			a_row.baseName = base ? base->GetName() : "";
			a_row.save = SaveActorFix(a_actor->GetFormID());
			a_row.sharedRef = SharedActorFix(a_actor, false);
			a_row.sharedBase = SharedActorFix(a_actor, true);
			a_row.source = ResolveActorFix(a_actor).source;
			a_row.handled = IsEligible(a_actor, a_cfg);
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

		// main thread
		void Scan(float a_radius)
		{
			std::vector<Row> found;
			auto*            player = RE::PlayerCharacter::GetSingleton();
			auto*            pl = RE::ProcessLists::GetSingleton();
			const auto       cfg = CopySettings();
			if (player && pl) {
				const auto                 origin = player->GetPosition();
				std::unordered_set<RE::FormID> seen;
				for (auto* list : { &pl->highActorHandles, &pl->middleHighActorHandles, &pl->middleLowActorHandles, &pl->lowActorHandles }) {
					for (auto& h : *list) {
						auto a = h.get();
						if (!a || a->IsPlayerRef() || a->IsDisabled() || !seen.insert(a->GetFormID()).second) {
							continue;
						}
						const float d = a->GetPosition().GetDistance(origin);
						if (d > a_radius || !IsHumanoid(a.get())) {
							continue;
						}
						Row r;
						r.id = a->GetFormID();
						r.name = a->GetDisplayFullName();
						auto* race = a->GetRace();
						r.race = race ? race->GetName() : "";
						r.dist = d;
						Fill(r, a.get(), cfg);
						found.push_back(std::move(r));
					}
				}
			}
			std::sort(found.begin(), found.end(), [](const Row& a, const Row& b) { return a.dist < b.dist; });
			logger::info("Nearby actors: {} within {:.0f} units", found.size(), a_radius);
			std::scoped_lock l(lock);
			rows = std::move(found);
			scannedRadius = a_radius;
			scannedOnce = true;
			scanning = false;
		}

		void RequestScan(float a_radius)
		{
			if (scanning.exchange(true)) {
				return;
			}
			SKSE::GetTaskInterface()->AddTask([a_radius]() { Scan(a_radius); });
		}

		// main thread: a row's values again after a change
		void Update(RE::FormID a_id)
		{
			auto* a = RE::TESForm::LookupByID<RE::Actor>(a_id);
			if (!a) {
				return;
			}
			const auto cfg = CopySettings();
			std::scoped_lock l(lock);
			for (auto& r : rows) {
				if (r.id == a_id) {
					Fill(r, a, cfg);
				}
			}
		}

		// main thread: every listed row (a shared base entry changes all actors of that NPC)
		void UpdateAll()
		{
			std::vector<RE::FormID> ids;
			{
				std::scoped_lock l(lock);
				for (auto& r : rows) {
					ids.push_back(r.id);
				}
			}
			for (auto id : ids) {
				Update(id);
			}
		}
	}

	namespace Menu
	{

		// Default / On / Off for one layer
		bool FixCombo(const char* a_id, std::optional<bool>& a_value, float a_width)
		{
			using namespace ImGuiMCP;
			int         cur = !a_value ? 0 : (*a_value ? 1 : 2);
			const char* names[3] = { I18n::T("Default"), I18n::T("On"), I18n::T("Off") };
			SetNextItemWidth(a_width);
			if (Combo(a_id, &cur, names, 3)) {
				a_value = cur == 0 ? std::nullopt : std::optional<bool>(cur == 1);
				return true;
			}
			return false;
		}

		void __stdcall RenderNearby()
		{
			using namespace ImGuiMCP;
			static int scope = 0;    // 0 this save, 1 shared by actor, 2 shared by base NPC
			const auto now = std::chrono::steady_clock::now();
			float      radius = CopySettings().nearbyRadius;
			if (now - Nearby::lastRender > std::chrono::milliseconds(500)) {
				Nearby::RequestScan(radius);  // the page was just opened: scan once
			}
			Nearby::lastRender = now;

			TextWrapped("%s", I18n::T("Actors around the player when this page was opened. Set the fix On or Off for any of them;\n"
						"Default follows \"Who is affected\" on the Settings page."));
			SetNextItemWidth(260.0f);
			if (SliderFloat(I18n::L("Scan radius").c_str(), &radius, 200.0f, 10000.0f, "%.0f")) {
				std::scoped_lock l(g_cfgLock);
				g_cfg.nearbyRadius = radius;
			}
			if (IsItemDeactivatedAfterEdit()) {
				IniSet("NearbyScanRadius", std::format("{:.0f}", radius));
			}
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Game units (about 70 units per metre). Press Rescan after changing it."));
			}
			SameLine();
			if (Button(I18n::L("Rescan").c_str())) {
				IniSet("NearbyScanRadius", std::format("{:.0f}", radius));
				Nearby::RequestScan(radius);
			}

			Text("%s", I18n::T("Changes apply to:"));
			SameLine();
			RadioButton(I18n::L("This save").c_str(), &scope, 0);
			SameLine();
			RadioButton(I18n::L("All saves, this actor").c_str(), &scope, 1);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Stored in SKSE\\Plugins\\DynamicClippingFix_Overrides.json under \"actors\", by the actor's reference.\n"
						   "Actors created in game (summons, some spawns) can only be set per save."));
			}
			SameLine();
			RadioButton(I18n::L("All saves, every actor of this NPC").c_str(), &scope, 2);
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Stored in the shared file under \"actorBases\", by the actor's base NPC: every actor made from\n"
						   "the same NPC (all Whiterun Guards, the same bandit type from a leveled list...) follows it.\n"
						   "Priority: this save, then the actor's shared entry, then its NPC's."));
			}
			const auto mode = CopySettings().mode;
			if (mode == 0) {
				TextDisabled("%s", I18n::T("\"Who is affected\" is Player only: actor settings are kept but not used."));
			}
			if (!g_fixEnabled) {
				TextDisabled("%s", I18n::T("The fix is switched off globally: only pieces given their own settings are fixed."));
			}

			std::vector<Nearby::Row> rows;
			float                    scanned;
			bool                     once;
			{
				std::scoped_lock l(Nearby::lock);
				rows = Nearby::rows;
				scanned = Nearby::scannedRadius;
				once = Nearby::scannedOnce;
			}
			std::map<RE::FormID, std::string> status;
			{
				std::scoped_lock l(g_selLock);
				status = g_status;
			}
			Separator();
			if (!once || Nearby::scanning) {
				Text("%s", I18n::T("Scanning..."));
				return;
			}
			Text("%s", I18n::F("{} actor(s) within {:.0f} units", rows.size(), scanned).c_str());
			if (rows.empty()) {
				return;
			}
			if (!BeginTable("nearby", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
				return;
			}
			TableSetupColumn(I18n::T("Actor"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
			TableSetupColumn(I18n::T("Distance"), ImGuiTableColumnFlags_WidthFixed, 70.0f);
			TableSetupColumn(I18n::T("Fix"), ImGuiTableColumnFlags_WidthFixed, 120.0f);
			TableSetupColumn(I18n::T("Handled"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
			TableSetupColumn(I18n::T("Result"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
			TableHeadersRow();
			for (auto& r : rows) {
				PushID(static_cast<int>(r.id));
				TableNextRow();
				TableNextColumn();
				Text("%s [%08X]", r.name.c_str(), r.id);
				if (IsItemHovered()) {
					SetTooltip("%s", I18n::F("Race: {}\nNPC: {}", r.race, r.baseName).c_str());
				}
				TableNextColumn();
				Text("%.0f", r.dist);
				TableNextColumn();
				std::optional<bool> v = scope == 0 ? r.save : scope == 1 ? r.sharedRef : r.sharedBase;
				const bool          can = scope == 0 || (scope == 1 ? r.refShareable : r.baseShareable);
				if (!can) {
					BeginDisabled();
				}
				if (FixCombo("##fix", v, 110.0f)) {
					const auto id = r.id;
					const int  sc = scope;
					SKSE::GetTaskInterface()->AddTask([id, sc, v]() {
						auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
						if (!a) {
							return;
						}
						if (sc == 0) {
							SetSaveActorFix(id, v);
						} else {
							SetSharedActorFix(a, sc == 2, v);
						}
						if (sc == 2) {
							Nearby::UpdateAll();
							ApplyModeChange();  // every actor of that NPC
						} else {
							Nearby::Update(id);
							Schedule(id, 0, true);
						}
					});
				}
				if (!can) {
					EndDisabled();
					if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
						SetTooltip("%s", I18n::T("Created in game: no stable key for the shared file. Set it for this save instead."));
					}
				}
				TableNextColumn();
				const char* src = kActorSourceNames[static_cast<int>(r.source)];
				Text("%s (%s)", I18n::T(r.handled ? "yes" : "no"), I18n::T(src));
				TableNextColumn();
				auto st = status.find(r.id);
				TextWrapped("%s", StatusText(st != status.end() ? st->second : (r.handled ? "waiting" : "-")).c_str());
				PopID();
			}
			EndTable();
		}
	}
}
