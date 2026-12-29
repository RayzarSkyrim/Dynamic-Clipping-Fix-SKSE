// Equipped armor menu page and its listing.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	namespace Listing
	{

		std::mutex          lock;
		std::string         bodyName;      // body shape of the listed actor (masks are per body name)
		BodyId              bodyId;        // ... and build
		RE::FormID          actor = 0x14;  // whose armor is listed
		std::string         note;
		std::vector<LArmor> armors;
		std::atomic<bool>   pending{ false };
		std::atomic<bool>   stale{ true };
		std::chrono::steady_clock::time_point last{};

		std::string SlotText(RE::TESForm* a_item)
		{
			auto* armor = a_item ? a_item->As<RE::TESObjectARMO>() : nullptr;
			if (!armor) {
				return {};
			}
			const auto  mask = static_cast<std::uint32_t>(armor->bipedModelData.bipedObjectSlots.underlying());
			std::string out;
			for (std::uint32_t b = 0; b < 32; ++b) {
				if (mask & (1u << b)) {
					out += std::format("{}{}", out.empty() ? "" : ", ", b + 30);
				}
			}
			return out;
		}

		// Main thread.
		void Build(RE::FormID a_id)
		{
			std::vector<LArmor> result;
			std::string         text;
			auto                target = RE::TESForm::LookupByID<RE::Actor>(a_id);
			if (!target || !target->Is3DLoaded()) {
				text = I18n::T("Actor not loaded.");
			} else {
				const auto              cfg = CopySettings();
				const auto              notSurface = SplitNames(cfg.notSurfaceNames);
				std::vector<ShapeEntry> entries;
				{
					const bool prev = t_quiet;
					t_quiet = true;
					Classify(target, cfg, &entries);
					t_quiet = prev;
				}
				auto  st = g_states.find(a_id);
				auto* skinArmor = target->GetSkin();
				for (auto& e : entries) {
					const RE::FormID form = e.item ? e.item->GetFormID() : 0;
					auto             ait = std::find_if(result.begin(), result.end(), [&](auto& a) { return a.form == form; });
					if (ait == result.end()) {
						LArmor a;
						a.form = form;
						a.isSkin = e.item == skinArmor;
						a.name = a.isSkin ? I18n::T("Body (skin)") : e.item ? e.item->GetName() : I18n::T("(unknown)");
						if (a.name.empty()) {
							a.name = I18n::T("(no name)");
						}
						auto* file = e.item ? e.item->GetFile(0) : nullptr;
						a.plugin = file ? std::string(file->GetFilename()) : std::string(I18n::T("created in game"));
						a.slots = SlotText(e.item);
						a.item = e.item;
						if (e.item && !a.isSkin) {
							const auto r = ResolveArmor(e.item);
							a.mode = r.mode;
							a.source = r.source;
							a.canShare = CanShare(e.item);
							const auto ro = ResolveArmorOn(e.item);
							a.on = ro.on;
							a.onSource = ro.source;
							a.weights = PieceWeights(e.item);
							a.weightsGlobal = cfg.weightMatch;
							std::scoped_lock ol(g_ovLock);
							a.hasSave = g_overrides.contains(form);
						}
						result.push_back(std::move(a));
						ait = std::prev(result.end());
					}
					const std::string name = e.geom->name.c_str();
					if (auto dup = std::find_if(ait->shapes.begin(), ait->shapes.end(), [&](auto& x) { return x.name == name && x.skin == e.skin; });
						dup != ait->shapes.end()) {
						++dup->copies;  // the same piece attached more than once
						dup->geoms.emplace_back(e.geom);
						continue;
					}
					LShape ls;
					ls.name = name;
					auto* part = e.geom->GetGeometryRuntimeData().skinInstance->skinPartition.get();
					ls.verts = part ? part->vertexCount : 0;
					ls.seeThrough = e.seeThrough;
					ls.alphaInfo = e.alphaInfo;
					ls.skin = e.skin;
					ls.mode = e.mode;
					ls.source = e.source;
					ls.on = e.on;
					ls.onSource = e.onSource;
					ls.key = e.key;
					if (e.item && !e.skin) {
						ls.weights = ShapeWeights(e.item, e.key);
						ls.weightsOn = e.weights;
					}
					ls.geoms.emplace_back(e.geom);
					std::string what;
					if (!e.used) {
						what = "left alone";
					} else {
						switch (e.role) {
						case Role::kCullBody:
							what = "body: hidden under pieces set to hide it";
							break;
						case Role::kReference:
							what = e.skin ? "body surface (pieces are pushed away from it)" : "body surface";
							break;
						case Role::kCover:
							what = cfg.cullEnabled ? "hides the body under it" : "hides the body under it (culling switched off)";
							break;
						case Role::kInflate:
							what = cfg.inflateEnabled ? "pushed out of the body" : "pushed out (pushing switched off)";
							break;
						}
						if ((e.role == Role::kCullBody || e.role == Role::kReference) && NameMatches(e.geom->name.c_str(), notSurface)) {
							what = e.role == Role::kCullBody ? "body: hidden under pieces set to hide it, never pushed against" :
							                                   "body part: never pushed against";
						}
					}
					bool          applied = false;
					std::uint32_t matched = 0;
					if (st != g_states.end()) {
						for (auto& m : st->second.mods) {
							if (m.geom.get() == e.geom && m.skin && m.ours && m.skin->skinPartition.get() == m.ours.get()) {
								applied = true;
								matched = m.weights ? static_cast<std::uint32_t>(m.weights->verts.size()) : 0;
							}
						}
					}
					ls.effect = std::format("{}{}{}{}", I18n::T(what), e.reasonUi.empty() || e.skin ? "" : " - " + e.reasonUi,
						applied ? std::string(" - ") + I18n::T("applied") : std::string(),
						matched ? std::string(" - ") + I18n::F("bone weights matched on {} vertices", matched) : std::string());
					ait->shapes.push_back(std::move(ls));
				}
				// body first, then armor in slot order as found
				std::stable_partition(result.begin(), result.end(), [](auto& a) { return a.isSkin; });
				if (Highlight::g_any) {
					std::vector<std::tuple<RE::FormID, std::string, RE::BSGeometry*>> shapes;
					for (auto& e : entries) {
						if (e.item && !e.skin) {
							shapes.emplace_back(e.item->GetFormID(), e.key, e.geom);
						}
					}
					Highlight::Sync(a_id, shapes);
				}
				if (result.empty()) {
					text = I18n::T("No skinned shapes found.");
				}
			}
			std::string body;
			BodyId      foundId;
			if (target && target->Is3DLoaded()) {
				std::vector<ShapeEntry> es;
				{
					const bool prev = t_quiet;
					t_quiet = true;
					Classify(target, CopySettings(), &es);
					t_quiet = prev;
				}
				for (auto& e : es) {
					if (e.skin && e.reason == "body") {
						body = e.geom->name.c_str();
						foundId = BodyIdOf(e.geom);
						break;
					}
				}
			}
			std::scoped_lock l(lock);
			if (a_id == Listing::actor) {
				armors = std::move(result);
				note = std::move(text);
				bodyName = std::move(body);
				Listing::bodyId = foundId;
			}
			last = std::chrono::steady_clock::now();
			pending = false;
			stale = false;
		}

		// Menu thread: refresh the listing now and then while the page is open.
		void RequestIfDue()
		{
			const auto now = std::chrono::steady_clock::now();
			RE::FormID id;
			{
				std::scoped_lock l(lock);
				if (!stale && now - last < 1s) {
					return;
				}
				id = actor;
			}
			if (pending.exchange(true)) {
				return;
			}
			SKSE::GetTaskInterface()->AddTask([id]() { Build(id); });
		}
	}

	// A mode changed in the menu: every affected actor is redone shortly after the last change.
	void ApplyModeChange()
	{
		Listing::stale = true;
		SKSE::GetTaskInterface()->AddTask([]() {
			const auto           cfg = CopySettings();
			std::set<RE::FormID> ids;
			for (auto& [id, st] : g_states) {
				ids.insert(id);
			}
			for (auto id : CandidateActors(cfg)) {
				ids.insert(id);
			}
			for (auto id : ids) {
				Schedule(id, 600, true);
			}
		});
	}

	namespace Menu
	{

		// Bone weight matching: Default (follows the next level up, shown in brackets), On, Off.
		bool WeightsCombo(const char* a_id, std::optional<bool>& a_value, bool a_inherited, float a_width)
		{
			using namespace ImGuiMCP;
			int               cur = !a_value ? 0 : (*a_value ? 1 : 2);
			const std::string def = I18n::F("Default ({})", I18n::T(a_inherited ? "on" : "off"));
			const char*       names[3] = { def.c_str(), I18n::T("On"), I18n::T("Off") };
			SetNextItemWidth(a_width);
			if (Combo(a_id, &cur, names, 3)) {
				a_value = cur == 0 ? std::nullopt : std::optional<bool>(cur == 1);
				return true;
			}
			return false;
		}

		bool ModeCombo(const char* a_label, Mode& a_mode)
		{
			using namespace ImGuiMCP;
			int cur = static_cast<int>(a_mode);
			SetNextItemWidth(130.0f);
			const char* names[4];
			for (int i = 0; i < 4; ++i) {
				names[i] = I18n::T(kModeNames[i]);
			}
			if (Combo(a_label, &cur, names, 4)) {
				a_mode = static_cast<Mode>(cur);
				return true;
			}
			return false;
		}

		void __stdcall RenderArmor()
		{
			using namespace ImGuiMCP;
			Listing::RequestIfDue();

			// whose equipment: the player, the actors set to On, and the one picked on the Nearby actors page
			std::vector<RE::FormID> ids{ 0x14 };
			{
				static std::mutex              cacheLock;
				static std::vector<RE::FormID> cached;
				static auto                    when = std::chrono::steady_clock::time_point{};
				const auto                     now = std::chrono::steady_clock::now();
				if (now - when > std::chrono::seconds(1)) {  // the shared entries need a look at the loaded actors
					when = now;
					SKSE::GetTaskInterface()->AddTask([]() {
						auto on = ActorsSetOn();
						std::scoped_lock l(cacheLock);
						cached = std::move(on);
					});
				}
				std::vector<RE::FormID> setOn;
				{
					std::scoped_lock l(cacheLock);
					setOn = cached;
				}
				for (auto id : setOn) {
					if (id != 0x14) {
						ids.push_back(id);
					}
				}
				RE::FormID shownNow;
				{
					std::scoped_lock l(Listing::lock);
					shownNow = Listing::actor;
				}
				if (std::find(ids.begin(), ids.end(), shownNow) == ids.end() && shownNow) {
					ids.push_back(shownNow);
				}
			}
			std::vector<std::string> labels;
			for (auto id : ids) {
				auto a = RE::TESForm::LookupByID<RE::Actor>(id);
				labels.push_back(std::format("{} [{:08X}]", a ? a->GetDisplayFullName() : I18n::T("(not loaded)"), id));
			}
			RE::FormID shown;
			{
				std::scoped_lock l(Listing::lock);
				shown = Listing::actor;
			}
			int sel = 0;
			for (int i = 0; i < static_cast<int>(ids.size()); ++i) {
				if (ids[i] == shown) {
					sel = i;
				}
			}
			std::vector<const char*> items;
			for (auto& t : labels) {
				items.push_back(t.c_str());
			}
			if (Combo(I18n::L("Actor").c_str(), &sel, items.data(), static_cast<int>(items.size()))) {
				std::scoped_lock l(Listing::lock);
				Listing::actor = ids[sel];
				Paint::g_poseReset = true;
				Listing::armors.clear();
				Listing::note = I18n::T("Loading...");
				Listing::stale = true;
			}
			TextWrapped("%s", I18n::T("Auto follows the main settings page. Changing a whole piece's mode also changes its shapes that had the "
						"piece's previous mode; shapes set differently keep their own."));
			int target = g_editShared ? 1 : 0;
			Text("%s", I18n::T("Changes apply to:"));
			SameLine();
			if (RadioButton(I18n::L("This save").c_str(), &target, 0)) {
				g_editShared = false;
			}
			SameLine();
			if (RadioButton(I18n::L("All saves (shared file)").c_str(), &target, 1)) {
				g_editShared = true;
			}
			if (IsItemHovered()) {
				SetTooltip("%s", I18n::T("Shared settings live in SKSE\\Plugins\\DynamicClippingFix_Overrides.json and apply to every save.\n"
						   "A save's own settings win over them. Armor created in game can only be set per save."));
			}
			SameLine();
			{
				const auto glows = Highlight::CountOn();
				if (!glows) {
					BeginDisabled();
				}
				const std::string label = (glows ? I18n::F("Remove all glows ({})", glows) : std::string(I18n::T("Remove all glows"))) + "###clearglows";
				if (Button(label.c_str())) {
					SKSE::GetTaskInterface()->AddTask([]() {
						Highlight::Clear();  // every box unchecked, every glow stopped (all actors)
						Listing::stale = true;
					});
				}
				if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					SetTooltip("%s", I18n::T("Unchecks every Glow and Glow piece box, for every actor, and removes their glows."));
				}
				if (!glows) {
					EndDisabled();
				}
			}
			SameLine();
			if (Button(I18n::L("Reload shared file").c_str())) {
				SKSE::GetTaskInterface()->AddTask([]() {
					LoadShared();
					ApplyModeChange();
				});
			}
			Separator();

			// --- mask painting happens in its own window
			{
				std::string msg;
				{
					std::scoped_lock l(Paint::lock);
					msg = Paint::g_message;
				}
				if (Paint::g_session) {
					TextDisabled("%s", I18n::F("Painting the keep-visible mask for '{}' in the mask painter window.", Paint::g_session->armorName).c_str());
				} else if (!msg.empty()) {
					TextDisabled("%s", msg.c_str());
				}
			}

			std::vector<Listing::LArmor> armors;
			std::string                  note;
			{
				std::scoped_lock l(Listing::lock);
				armors = Listing::armors;
				note = Listing::note;
			}
			if (!note.empty()) {
				TextWrapped("%s", note.c_str());
			}
			for (auto& a : armors) {
				PushID(static_cast<int>(a.form));
				const std::string header = a.isSkin ? std::format("{}###armor", a.name) :
				                                      std::format("{}{}  [{:08X}, {}]  {}###armor", a.name,
														  a.hasSave ? std::string("  ") + I18n::T("(this save)") : std::string(), a.form, a.plugin,
														  I18n::F("slots {}", a.slots));
				if (CollapsingHeader(header.c_str())) {
					if (!a.isSkin && a.item) {
						std::vector<std::string> names;
						for (auto& sh : a.shapes) {
							if (!sh.skin) {
								names.push_back(sh.key);
							}
						}
						bool on = a.on;
						if (Checkbox(I18n::L("Fix this piece").c_str(), &on) && on != a.on) {
							SetArmorOn(a.item, on);
							ApplyModeChange();
						}
						SameLine();
						TextDisabled("[%s]", I18n::T(kSourceNames[static_cast<int>(a.onSource)]));
						if (IsItemHovered()) {
							SetTooltip("%s", I18n::T("Off: none of its shapes are changed and the body is not hidden under it.\nThe modes below are kept for when it is switched back on."));
						}
						if (!a.on) {
							BeginDisabled();
						}
						Mode m = a.mode;
						if (ModeCombo("Whole piece", m) && m != a.mode) {
							SetArmorMode(a.item, m, names);
							ApplyModeChange();
						}
						SameLine();
						TextDisabled("[%s]", I18n::T(kSourceNames[static_cast<int>(a.source)]));
						Text("%s", I18n::T("Bone weights"));
						SameLine();
						{
							auto v = a.weights.on;
							if (WeightsCombo("##pieceweights", v, a.weightsGlobal, 150.0f) && v != a.weights.on) {
								SetArmorWeights(a.item, v);
								ApplyModeChange();
							}
							if (IsItemHovered()) {
								SetTooltip("%s", I18n::T("Match this piece's bone weights to the body (animation clipping).\n"
										   "Default follows the main Settings page. Shapes can be set on their own below."));
							}
							SameLine();
							TextDisabled("[%s]", a.weights.on ? I18n::T(kSourceNames[static_cast<int>(a.weights.source)]) : I18n::T("main setting"));
						}
						if (!a.on) {
							EndDisabled();
						}
						{
							std::vector<RE::NiPointer<RE::BSGeometry>> all;
							for (auto& sh : a.shapes) {
								if (!sh.skin) {
									all.insert(all.end(), sh.geoms.begin(), sh.geoms.end());
								}
							}
							const std::string id = Highlight::Id(shown, a.form, "*");
							bool              glow = Highlight::IsOn(id);
							SameLine();
							if (Checkbox(I18n::L("Glow piece").c_str(), &glow)) {
								Highlight::Set(shown, id, glow);
							}
							if (IsItemHovered()) {
								SetTooltip("%s", I18n::T("Visual aid only - not saved. The glow shows once the game is running\n(or while paused, if the game allows it)."));
							}
						}
						if (a.canShare) {
							if (Button(I18n::L("Save this piece to the shared file").c_str())) {
								SavePieceToShared(a.item, names);
								ApplyModeChange();
							}
							if (IsItemHovered()) {
								SetTooltip("%s", I18n::T("Its current modes become the shared settings for every save,\nand this save's own settings for it are dropped."));
							}
						} else {
							TextDisabled("%s", I18n::T("Created in game: settings are kept in this save only."));
						}
						{
							std::string bodyName;
							BodyId      bodyId;
							{
								std::scoped_lock l(Listing::lock);
								bodyName = Listing::bodyName;
								bodyId = Listing::bodyId;
							}
							const auto k = ResolveKeep(a.item, bodyName, bodyId);
							std::string label = k.has && !k.keep.empty() ?
							                        I18n::F("Edit keep-visible mask ({} points, {})", k.keep.size(), I18n::T(kSourceNames[static_cast<int>(k.source)])) :
							                        std::string(I18n::T("Paint keep-visible mask"));
							if (k.others) {
								label += "  " + I18n::F("[+{} for other '{}' bodies]", k.others, bodyName);
							}
							label += "###keepmask";
							if (Button(label.c_str())) {
								{
									std::scoped_lock l(Paint::lock);
									Paint::g_message.clear();
								}
								Paint::g_session.reset();
								Paint::Begin(shown, a.item);
							}
							if (IsItemHovered()) {
								SetTooltip("%s", I18n::T("Paint body areas this piece must never hide (for outfits whose culling hides too much).\nSaved like the modes: this save or the shared file."));
							}
						}
						if (a.hasSave) {
							SameLine();
							if (Button(I18n::L("Use shared settings").c_str())) {
								ResetPieceToShared(a.item);
								ApplyModeChange();
							}
							if (IsItemHovered()) {
								SetTooltip("%s", I18n::T("Drops this save's own settings for the piece."));
							}
						}
					}
					Indent();
					int row = 0;
					for (auto& sh : a.shapes) {
						PushID(row++);
						if (sh.skin) {
							TextDisabled("%s", I18n::T("(body)"));
						} else {
							// piece switched off: every shape shows off and cannot be changed; their own
							// states are kept and come back when the piece is switched on again
							bool on = a.on && sh.on;
							if (!a.on) {
								BeginDisabled();
							}
							if (Checkbox("##on", &on) && a.on && on != sh.on && a.item) {
								SetShapeOn(a.item, sh.key, on);
								ApplyModeChange();
							}
							if (!a.on) {
								EndDisabled();
							}
							if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
								if (a.on) {
									SetTooltip("%s", I18n::F("Fix this shape ({})", I18n::T(kSourceNames[static_cast<int>(sh.onSource)])).c_str());
								} else {
									SetTooltip("%s", I18n::F("Off with the piece. Its own setting when the piece is on: {} ({})", I18n::T(sh.on ? "on" : "off"),
										I18n::T(kSourceNames[static_cast<int>(sh.onSource)])).c_str());
								}
							}
							SameLine();
							if (!sh.on || !a.on) {
								BeginDisabled();
							}
							Mode m = sh.mode;
							if (ModeCombo("##mode", m) && m != sh.mode && a.item) {
								SetShapeMode(a.item, sh.key, m);
								ApplyModeChange();
							}
							SameLine();
							{
								auto       v = sh.weights.on;
								const bool inherited = a.weights.on ? *a.weights.on : a.weightsGlobal;
								if (WeightsCombo("##shapeweights", v, inherited, 120.0f) && v != sh.weights.on && a.item) {
									SetShapeWeights(a.item, sh.key, v);
									ApplyModeChange();
								}
								if (IsItemHovered()) {
									SetTooltip("%s", I18n::F("Bone weights for this shape: {} ({}). Default follows the piece.",
										I18n::T(sh.weightsOn ? "on" : "off"),
										sh.weights.on ? I18n::T(kSourceNames[static_cast<int>(sh.weights.source)]) : I18n::T("from the piece or the main setting")).c_str());
								}
							}
							if (!sh.on || !a.on) {
								EndDisabled();
							}
						}
						SameLine();
						Text("%s", sh.name.c_str());
						if (!sh.geoms.empty()) {
							const std::string id = Highlight::Id(shown, a.form, sh.key);
							bool              glow = Highlight::IsOn(id);
							SameLine();
							if (Checkbox(I18n::L("Glow").c_str(), &glow)) {
								Highlight::Set(shown, id, glow);
							}
						}
						if (!sh.skin) {
							SameLine();
							TextDisabled("[%s]", I18n::T(kSourceNames[static_cast<int>(sh.source)]));
						}
						SameLine();
						{
							std::string info = I18n::F("{} vertices", sh.verts);
							if (sh.seeThrough) {
								info += I18n::F(", see-through ({})", sh.alphaInfo);
							}
							if (sh.copies > 1) {
								info += I18n::F(", attached {}x", sh.copies);
							}
							TextDisabled("%s", info.c_str());
						}
						TextDisabled("    %s", sh.effect.c_str());
						PopID();
					}
					Unindent();
				}
				PopID();
			}
		}
	}
}
