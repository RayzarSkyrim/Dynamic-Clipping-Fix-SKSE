// Per-actor processing: classifying worn shapes, background jobs, applying and verifying results.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	std::unordered_map<RE::FormID, ActorState> g_states;  // main thread only

	std::vector<std::pair<std::chrono::steady_clock::time_point, RE::NiPointer<RE::NiSkinPartition>>> g_graveyard;  // main thread only

	void Bury(const RE::NiPointer<RE::NiSkinPartition>& a_part)
	{
		if (a_part) {
			g_graveyard.push_back({ std::chrono::steady_clock::now() + 10s, a_part });
		}
	}

	void BuryMod(const Modified& a_mod)
	{
		Unpublish(a_mod.geom.get());
		Bury(a_mod.ours);
		Bury(a_mod.original);
	}

	void PurgeGraveyard()
	{
		const auto now = std::chrono::steady_clock::now();
		std::erase_if(g_graveyard, [&](auto& e) { return e.first <= now; });
	}

	Modified* FindMod(ActorState& a_state, RE::BSGeometry* a_geom)
	{
		for (auto& m : a_state.mods) {
			if (m.geom.get() == a_geom) {
				return &m;
			}
		}
		return nullptr;
	}

	PushPresence CheckPush(RE::NiSkinPartition* a_part, bool a_fullPrec, const std::vector<PushSample>& a_samples)
	{
		if (!a_part || a_samples.empty()) {
			return PushPresence::kUnknown;
		}
		Layout      L;
		std::string why;
		if (!BuildLayout(a_part, L, why)) {
			return PushPresence::kUnknown;
		}
		L.fullPrec = a_fullPrec;
		int present = 0, total = 0;
		for (auto& smp : a_samples) {
			if (smp.block >= L.blocks.size() || smp.local >= L.blocks[smp.block].count) {
				return PushPresence::kUnknown;
			}
			// "after" was read back from the buffer right after writing, so an untouched vertex
			// matches it exactly (in either position encoding)
			const Vec c = ReadPos(L, L.blocks[smp.block], smp.local);
			++total;
			if ((c - smp.after).Len() <= 1e-4f) {
				++present;
			}
		}
		return present * 2 > total ? PushPresence::kPresent : PushPresence::kMissing;
	}

	std::vector<PushSample> SampleAfterPush(RE::NiSkinPartition* a_part, bool a_fullPrec, const std::vector<Vec>& a_push)
	{
		std::vector<PushSample> out;
		Layout                  L;
		std::string             why;
		if (!a_part || !BuildLayout(a_part, L, why) || L.total != a_push.size()) {
			return out;
		}
		L.fullPrec = a_fullPrec;
		std::vector<std::pair<std::uint32_t, std::uint32_t>> pushed;  // (block, local)
		for (std::uint32_t b = 0; b < L.blocks.size(); ++b) {
			for (std::uint32_t l = 0; l < L.blocks[b].count; ++l) {
				const Vec& d = a_push[L.blocks[b].offset + l];
				if (d.Dot(d) > 1e-8f) {
					pushed.push_back({ b, l });
				}
			}
		}
		// spread over the whole shape, so a rewrite of any part of it shows
		const std::size_t want = std::min<std::size_t>(pushed.size(), 128);
		for (std::size_t k = 0; k < want; ++k) {
			const auto [b, l] = pushed[k * pushed.size() / want];
			const Vec now = ReadPos(L, L.blocks[b], l);
			out.push_back({ b, l, now - a_push[L.blocks[b].offset + l], now });
		}
		return out;
	}

	bool RestorePushIfLost(Modified& a_mod)
	{
		if (a_mod.role != Role::kInflate || a_mod.localPush.empty() || !a_mod.ours || !a_mod.skin ||
			a_mod.skin->skinPartition.get() != a_mod.ours.get()) {
			return false;
		}
		if (CheckPush(a_mod.ours.get(), a_mod.fullPrec, a_mod.samples) != PushPresence::kMissing) {
			return false;
		}
		std::string why;
		if (!PushInPlace(a_mod.ours.get(), a_mod.fullPrec, a_mod.localPush, 1.0f, why)) {
			logger::info("  '{}': could not put the push back ({})", a_mod.geom->name.c_str(), why);
			return false;
		}
		a_mod.samples = SampleAfterPush(a_mod.ours.get(), a_mod.fullPrec, a_mod.localPush);
		PublishMod(a_mod);
		return true;
	}

	bool RestoreWeightsIfLost(Modified& a_mod)
	{
		if (!a_mod.weights || a_mod.weights->Empty() || !a_mod.ours || !a_mod.skin || a_mod.skin->skinPartition.get() != a_mod.ours.get()) {
			return false;
		}
		if (WeightsMissing(a_mod.ours.get(), *a_mod.weights) <= 0) {
			return false;
		}
		std::string why;
		if (!WriteWeights(a_mod.ours.get(), *a_mod.weights, true, why)) {
			logger::info("  '{}': could not put the bone weights back ({})", a_mod.geom->name.c_str(), why);
			return false;
		}
		return true;
	}

	void PublishMod(const Modified& a_mod)
	{
		const bool push = a_mod.role == Role::kInflate && !a_mod.localPush.empty();
		const bool weights = a_mod.weights && !a_mod.weights->Empty();
		if (!push && !weights) {
			Unpublish(a_mod.geom.get());
			return;
		}
		static const std::vector<Vec>        noPush;
		static const std::vector<PushSample> noSamples;
		Publish(a_mod.geom.get(), push ? a_mod.localPush : noPush, push ? a_mod.samples : noSamples, a_mod.fullPrec, a_mod.weights);
	}

	void RevertMod(Modified& a_mod)
	{
		Unpublish(a_mod.geom.get());
		if (!a_mod.skin || a_mod.skin->skinPartition.get() != a_mod.ours.get()) {
			return;
		}
		if (a_mod.weights && !a_mod.weights->Empty() && (a_mod.inPlace || a_mod.adopted)) {
			// another mod's partition carries our bone weights: put its own back
			std::string why;
			if (!WriteWeights(a_mod.ours.get(), *a_mod.weights, false, why)) {
				logger::warn("  '{}': could not put the original bone weights back: {}", a_mod.geom->name.c_str(), why);
			}
			a_mod.weights.reset();
			if (a_mod.role == Role::kCover) {
				Bury(a_mod.original);
				a_mod.original = a_mod.ours;  // the other mod's own result again
				a_mod.ours.reset();
				a_mod.adopted = false;
				return;
			}
		}
		if (a_mod.inPlace || (a_mod.adopted && a_mod.role == Role::kInflate && !a_mod.localPush.empty())) {
			// take the push back out; the partition then is the other mod's own result again
			std::string why;
			if (PushInPlace(a_mod.ours.get(), a_mod.fullPrec, a_mod.localPush, -1.0f, why)) {
				a_mod.original = a_mod.ours;
				a_mod.ours.reset();
				a_mod.inPlace = false;
				a_mod.adopted = false;
			} else {
				logger::warn("  '{}': could not remove push: {}", a_mod.geom->name.c_str(), why);
			}
			return;
		}
		if (!a_mod.original) {
			return;
		}
		if (!a_mod.adopted) {
			a_mod.skin->skinPartition = a_mod.original;
			return;
		}
		// Another mod's partition carries our change: put the hidden triangles back in place.
		auto* cur = a_mod.ours.get();
		auto* org = a_mod.original.get();
		if (a_mod.role == Role::kCullBody && cur->numPartitions == org->numPartitions) {
			for (std::uint32_t p = 0; p < cur->numPartitions; ++p) {
				auto& cp = cur->partitions[p];
				auto& op = org->partitions[p];
				if (cp.triangles != op.triangles || !cp.buffData || !op.buffData || !cp.buffData->rawIndexData || !op.buffData->rawIndexData) {
					return;
				}
				std::memcpy(cp.buffData->rawIndexData, op.buffData->rawIndexData, cp.triangles * 3u * sizeof(std::uint16_t));
				Upload(cp.buffData->indexBuffer, cp.buffData->rawIndexData, cp.triangles * 3u * sizeof(std::uint16_t));
			}
			// The other mod's partition is the unchanged shape again: it becomes the original, so the
			// next pass rebuilds from it instead of taking it for our finished result.
			Bury(a_mod.original);
			a_mod.original = a_mod.ours;
			a_mod.ours.reset();
			a_mod.adopted = false;
		} else {
			logger::info("  '{}': push kept until the piece is re-equipped (another mod rebuilt it)", a_mod.geom->name.c_str());
		}
	}

	// Never repeats, so a result computed for a dropped record can't match a later one.
	std::uint32_t NextGeneration()
	{
		static std::uint32_t generation = 0;  // main thread only
		return ++generation;
	}

	void RevertActor(RE::FormID a_id, bool a_unloaded)
	{
		SetTracked(a_id, false);
		auto it = g_states.find(a_id);
		if (it == g_states.end()) {
			return;
		}
		for (auto& m : it->second.mods) {
			Unpublish(m.geom.get());
			// the 3D is gone and only this record still holds the shape: nothing to put back
			if (!a_unloaded || !m.geom || m.geom->GetRefCount() > 1) {
				RevertMod(m);
			}
			BuryMod(m);
		}
		if (!it->second.busy) {
			g_states.erase(it);
			return;
		}
		it->second.mods.clear();  // a computation is running: FinishJob drops the record
		it->second.generation = NextGeneration();
	}

	bool HasLightingShader(RE::BSGeometry* a_geom)
	{
		auto* sp = a_geom->GetGeometryRuntimeData().shaderProperty.get();
		return sp && netimmerse_cast<RE::BSLightingShaderProperty*>(sp) != nullptr;
	}

	bool IsFluidLayer(RE::BSGeometry* a_geom)
	{
		return std::string_view(a_geom->name.c_str()).starts_with("PPA Fluid");
	}

	// RaceMenu overlays: "<part> [Ovl<n>]", spell overlays "[SOvl<n>]" (face ones "[FOvl<n>]" /
	// "[SFOvl<n>]" in some versions). RaceMenu attaches them outside the worn items and they share the
	// body's skin instance, so they follow its culling; this only guards setups that put them inside.
	bool IsRaceMenuOverlay(RE::BSGeometry* a_geom)
	{
		std::string_view n(a_geom->name.c_str());
		if (n.empty() || n.back() != ']') {
			return false;
		}
		const auto open = n.rfind('[');
		if (open == std::string_view::npos) {
			return false;
		}
		auto inner = n.substr(open + 1, n.size() - open - 2);
		if (inner.starts_with('S')) {
			inner.remove_prefix(1);
		}
		if (inner.starts_with('F')) {
			inner.remove_prefix(1);
		}
		if (!inner.starts_with("Ovl")) {
			return false;
		}
		inner.remove_prefix(3);
		return !inner.empty() && std::all_of(inner.begin(), inner.end(), [](char c) { return c >= '0' && c <= '9'; });
	}

	bool IsSkinShape(RE::BSGeometry* a_geom)
	{
		auto prop = a_geom->GetGeometryRuntimeData().shaderProperty.get();
		auto mat = prop ? prop->GetBaseMaterial() : nullptr;
		return mat && mat->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGenRGBTint;
	}

	bool SkipSlot(std::uint32_t a_index)
	{
		// head, hair, long hair, ears, and weapon/quiver objects
		return a_index == 0 || a_index == 1 || a_index == 11 || a_index == 13 || a_index >= 32;
	}

	bool Modifies(Role a_role) { return a_role == Role::kCullBody || a_role == Role::kInflate; }

	// See-through: alpha blending or alpha testing set, or the material is less than fully opaque.
	std::string AlphaInfo(RE::BSGeometry* a_geom)
	{
		auto&       rd = a_geom->GetGeometryRuntimeData();
		std::string out;
		if (auto* a = rd.alphaProperty.get()) {
			if (a->alphaFlags & 0x0001) {
				out += "alpha blend";
			}
			if (a->alphaFlags & 0x0200) {
				out += std::format("{}alpha test", out.empty() ? "" : ", ");
			}
		}
		if (auto* sp = rd.shaderProperty.get(); sp && sp->QMaterialAlpha() < 0.999f) {
			out += std::format("{}material alpha {:.2f}", out.empty() ? "" : ", ", sp->QMaterialAlpha());
		}
		return out;
	}

	bool IsSeeThrough(RE::BSGeometry* a_geom)
	{
		auto& rd = a_geom->GetGeometryRuntimeData();
		if (auto* a = rd.alphaProperty.get(); a && (a->alphaFlags & 0x0001 || a->alphaFlags & 0x0200)) {
			return true;
		}
		if (auto* sp = rd.shaderProperty.get(); sp && sp->QMaterialAlpha() < 0.999f) {
			return true;
		}
		return false;
	}

	// Body shape(s) among an item's shapes: by name, else the largest skin shape, else a
	// non-skin shape with a body name.
	std::vector<RE::BSGeometry*> FindBodies(const std::vector<RE::BSGeometry*>& a_skin, const std::vector<RE::BSGeometry*>& a_other,
		const std::vector<std::string>& a_bodyNames, bool a_allowLargest)
	{
		std::vector<RE::BSGeometry*> bodies;
		for (auto g : a_skin) {
			if (NameMatches(g->name.c_str(), a_bodyNames)) {
				bodies.push_back(g);
			}
		}
		if (bodies.empty() && a_allowLargest && !a_skin.empty()) {
			bodies.push_back(*std::max_element(a_skin.begin(), a_skin.end(), [](auto* a, auto* b) {
				auto pa = a->GetGeometryRuntimeData().skinInstance->skinPartition.get();
				auto pb = b->GetGeometryRuntimeData().skinInstance->skinPartition.get();
				return (pa ? pa->vertexCount : 0) < (pb ? pb->vertexCount : 0);
			}));
		}
		if (bodies.empty()) {
			for (auto g : a_other) {
				if (NameMatches(g->name.c_str(), a_bodyNames)) {
					bodies.push_back(g);
				}
			}
		}
		return bodies;
	}

	// Genital addons (Schlongs of Skyrim, The New Gentleman): an item carrying one of the keywords, or in
	// Schlongs of Skyrim's genital armor list, or a shape The New Gentleman attaches to the skin in slot 52.
	bool IsGenitalItem(RE::TESForm* a_item, const std::vector<std::string>& a_keywords)
	{
		auto* armor = a_item ? a_item->As<RE::TESObjectARMO>() : nullptr;
		if (!armor) {
			return false;
		}
		if (!a_keywords.empty()) {
			for (std::uint32_t k = 0; k < armor->numKeywords; ++k) {
				auto* kw = armor->keywords[k];
				if (!kw) {
					continue;
				}
				std::string ed = kw->GetFormEditorID();
				std::transform(ed.begin(), ed.end(), ed.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (std::find(a_keywords.begin(), a_keywords.end(), ed) != a_keywords.end()) {
					return true;
				}
			}
		}
		static RE::BGSListForm* sosList = []() -> RE::BGSListForm* {
			auto* dh = RE::TESDataHandler::GetSingleton();
			return dh ? dh->LookupForm<RE::BGSListForm>(0x000D65, "Schlongs of Skyrim - Core.esm") : nullptr;  // SOS_GenitalArmors
		}();
		return sosList && sosList->HasForm(armor);
	}

	// Shapes an actor's details were last logged for: they are logged again only when those change.
	std::unordered_map<RE::FormID, std::uint64_t> g_loggedShapes;  // main thread only

	std::vector<Candidate> Classify(RE::Actor* a_actor, const Settings& a_cfg, std::vector<ShapeEntry>* a_list, std::vector<std::string>* a_log)
	{
		std::vector<Candidate> out;
		const auto&            biped = a_actor->GetBiped(false);
		if (!biped) {
			return out;
		}
		const auto bodyNames = SplitNames(a_cfg.bodyNames);
		const auto ignoreNames = SplitNames(a_cfg.ignoreNames);
		const auto genitalKeywords = SplitNames(a_cfg.genitalKeywords);
		const auto genitalNames = SplitNames(a_cfg.genitalNames);
		// slot numbers (30-61) -> armor slot bits
		std::uint32_t excludeMask = 0;
		for (auto& t : SplitNames(a_cfg.excludeSlots)) {
			try {
				const int n = std::stoi(t);
				if (n >= 30 && n <= 61) {
					excludeMask |= 1u << (n - 30);
				}
			} catch (...) {
			}
		}
		auto*      skinArmor = a_actor->GetSkin();
		// the body that gets hidden: the copy inside the slot 32 piece, or the skin's own body
		auto* bodyItem = biped->objects[RE::BIPED_OBJECTS::kBody].item;
		if (bodyItem && bodyItem != skinArmor && !bodyItem->Is(RE::FormType::Armor)) {
			bodyItem = nullptr;
		}

		std::vector<ShapeEntry>             entries;
		std::unordered_set<RE::NiAVObject*> seenRoots;
		std::unordered_set<RE::BSGeometry*> seenGeoms;
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kTotal; ++i) {
			auto& obj = biped->objects[i];
			auto  root = obj.partClone.get();
			if (!root || SkipSlot(i) || !seenRoots.insert(root).second) {
				continue;
			}
			const bool isSkin = obj.item == skinArmor;
			const bool hasBody = bodyItem && obj.item == bodyItem;  // every copy of the slot 32 item
			// genital addon: the whole item (own item with a genital keyword or in SOS's list, or the
			// skin's slot 52 attachment where The New Gentleman puts it), or shapes by name below
			const bool genitalItem = (isSkin && i == 22) || (!hasBody && IsGenitalItem(obj.item, genitalKeywords));
			std::vector<std::string> genital;  // genital addons: never handled

			std::vector<RE::BSGeometry*> skinShapes, otherShapes;
			std::vector<std::string>     unlit;  // shapes without a lighting shader: never handled
			std::vector<std::string>     fluid;  // PPA cum layers: never handled
			std::vector<std::string>     overlays;  // RaceMenu overlays: never handled
			std::unordered_set<RE::BSGeometry*> genitalSurface;  // genital addon skin shapes kept as body surface
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) -> RE::BSVisit::BSVisitControl {
				if (!g || !seenGeoms.insert(g).second || g->GetFlags().any(RE::NiAVObject::Flag::kHidden)) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (!g->GetGeometryRuntimeData().skinInstance) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				// Only shapes drawn with a lighting shader are real surfaces. Shapes with no shader or
				// another shader type (physics proxies such as VirtualBody / VirtualGround, effect
				// layers) are dropped here, before any name list, mode or saved override is looked at,
				// so nothing is ever applied to them and they are not listed anywhere.
				if (!HasLightingShader(g)) {
					unlit.emplace_back(g->name.c_str());
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				// Cum layers of Penetration Physics (PPA) and RaceMenu overlays: copies of the mesh they
				// cover, drawn over it. Never handled, whatever any list or override says.
				if (IsFluidLayer(g)) {
					fluid.emplace_back(g->name.c_str());
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (IsRaceMenuOverlay(g)) {
					overlays.emplace_back(g->name.c_str());
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (genitalItem || NameMatches(g->name.c_str(), genitalNames)) {
					// never changed; with "use as body surface" its skin shapes still count as body parts
					if (a_cfg.genitalSurface && IsSkinShape(g)) {
						genitalSurface.insert(g);
						skinShapes.push_back(g);
					} else {
						genital.emplace_back(g->name.c_str());
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				(IsSkinShape(g) ? skinShapes : otherShapes).push_back(g);
				return RE::BSVisit::BSVisitControl::kContinue;
			});

			if (a_log) {
				std::string skipped;
				if (!unlit.empty()) {
					skipped = std::format(", {} skipped (no lighting shader):", unlit.size());
					for (auto& n : unlit) {
						skipped += std::format(" '{}'", n);
					}
				}
				if (!fluid.empty()) {
					skipped += std::format(", {} skipped (PPA fluid layer):", fluid.size());
					for (auto& n : fluid) {
						skipped += std::format(" '{}'", n);
					}
				}
				if (!overlays.empty()) {
					skipped += std::format(", {} skipped (RaceMenu overlay):", overlays.size());
					for (auto& n : overlays) {
						skipped += std::format(" '{}'", n);
					}
				}
				if (!genital.empty()) {
					skipped += std::format(", {} skipped (genital addon):", genital.size());
					for (auto& n : genital) {
						skipped += std::format(" '{}'", n);
					}
				}
				if (!genitalSurface.empty()) {
					skipped += std::format(", {} genital addon shape(s) used as body surface only", genitalSurface.size());
				}
				a_log->push_back(std::format("  slot {} {}: '{}' [{:08X}], {} skin + {} other shapes{}", i + 30, hasBody ? "(body)" : isSkin ? "(skin)" : "",
					obj.item ? obj.item->GetName() : "", obj.item ? obj.item->GetFormID() : 0, skinShapes.size(), otherShapes.size(), skipped));
			}

			// the largest-skin-shape fallback only for the slot 32 attachment itself, so a hands or
			// feet mesh of the same item is never taken for the body
			std::vector<RE::BSGeometry*> bodySkin;
			for (auto g : skinShapes) {
				if (!genitalSurface.contains(g)) {
					bodySkin.push_back(g);
				}
			}
			const auto bodies = hasBody ? FindBodies(bodySkin, otherShapes, bodyNames, i == RE::BIPED_OBJECTS::kBody) :
			                              std::vector<RE::BSGeometry*>{};
			auto isBody = [&](RE::BSGeometry* g) { return std::find(bodies.begin(), bodies.end(), g) != bodies.end(); };

			for (auto g : skinShapes) {
				ShapeEntry e{ g, obj.item, true };
				if (NameMatches(g->name.c_str(), ignoreNames)) {
					e.used = false;
					e.reason = "ignored by name list";
					e.reasonUi = I18n::T(e.reason);
				} else {
					e.role = isBody(g) ? Role::kCullBody : Role::kReference;
					e.reason = isBody(g) ? "body" : "body part";
					e.reasonUi = I18n::T(e.reason);
				}
				entries.push_back(std::move(e));
			}
			for (auto g : otherShapes) {
				ShapeEntry e{ g, obj.item, false };
				e.torso = hasBody && !isSkin;
				if (isBody(g)) {
					e.skin = true;
					e.role = Role::kCullBody;
					e.reason = "body";
					entries.push_back(std::move(e));
					continue;
				}
				if (isSkin || !obj.item) {
					continue;  // the skin's own extra shapes are not outfit pieces
				}
				const std::string name = g->name.c_str();
				std::uint32_t     itemMask = 0;
				if (auto* armor = obj.item->As<RE::TESObjectARMO>()) {
					itemMask = static_cast<std::uint32_t>(armor->bipedModelData.bipedObjectSlots.underlying());
				}
				// jewelry: uses an excluded slot and not the body slot (32)
				const bool excludedSlot = (itemMask & excludeMask) != 0 && (itemMask & (1u << 2)) == 0;
				e.seeThrough = IsSeeThrough(g);
				if (e.seeThrough) {
					e.alphaInfo = AlphaInfo(g);
				}
				e.key = NormalizeShapeName(name);
				const auto res = ResolveShape(obj.item, e.key);
				e.mode = res.mode;
				e.source = res.source;
				const auto pieceOn = ResolveArmorOn(obj.item);
				const auto shapeOn = ResolveShapeOn(obj.item, e.key);
				e.on = shapeOn.on;
				e.onSource = shapeOn.source;
				Mode eff = e.mode;
				if (!pieceOn.on || !shapeOn.on) {
					eff = Mode::kOff;
					const auto* src = kSourceNames[static_cast<int>(pieceOn.on ? shapeOn.source : pieceOn.source)];
					e.reason = std::format("fix switched off for the {} ({})", pieceOn.on ? "shape" : "piece", src);
					e.reasonUi = pieceOn.on ? I18n::F("fix switched off for the shape ({})", I18n::T(src)) :
					                          I18n::F("fix switched off for the piece ({})", I18n::T(src));
				} else if (eff == Mode::kAuto) {
					// whole fix switched off: Auto shapes are left alone unless the piece or the shape was
					// switched on explicitly (this save or the shared file)
					const bool explicitOn = pieceOn.source != Source::kDefault || shapeOn.source != Source::kDefault;
					if (!g_fixEnabled && !explicitOn) {
						eff = Mode::kOff;
						e.reason = "auto: fix switched off globally";
						e.reasonUi = I18n::T(e.reason);
					} else if (excludedSlot) {
						eff = Mode::kOff;
						e.reason = "auto: excluded slot";
						e.reasonUi = I18n::T(e.reason);
					} else if (NameMatches(name, ignoreNames)) {
						eff = Mode::kOff;
						e.reason = "auto: ignored by name list";
						e.reasonUi = I18n::T(e.reason);
					} else if (a_cfg.torsoMode != 0) {
						eff = Mode::kPush;
						e.reason = "auto";
						e.reasonUi = I18n::T(e.reason);
					} else if (e.seeThrough && a_cfg.alphaPush) {
						eff = Mode::kPush;  // the body must stay visible under lace or sheer parts: push instead
						e.reason = "auto: see-through, pushed out instead of hiding the body";
						e.reasonUi = I18n::T(e.reason);
					} else {
						eff = Mode::kHide;
						e.reason = "auto";
						e.reasonUi = I18n::T(e.reason);
					}
				} else {
					e.reason = std::format("set ({})", kSourceNames[static_cast<int>(e.source)]);
					e.reasonUi = I18n::F("set ({})", I18n::T(kSourceNames[static_cast<int>(e.source)]));
				}
				if (eff == Mode::kOff) {
					e.used = false;
				} else {
					e.role = eff == Mode::kHide ? Role::kCover : Role::kInflate;
				}
				e.weights = ResolveWeights(obj.item, e.key, a_cfg.weightMatch).on;
				entries.push_back(std::move(e));
			}
		}

		// no body culling without something to hide it (or with culling switched off)
		const bool anyCover = std::any_of(entries.begin(), entries.end(), [](auto& e) { return e.used && e.role == Role::kCover; });
		for (auto& e : entries) {
			if (e.used && e.role == Role::kCullBody && (!anyCover || !a_cfg.cullEnabled)) {
				e.role = Role::kReference;
			}
			if (e.used) {
				out.push_back({ e.geom, e.role, e.torso, e.item, e.weights && (e.role == Role::kInflate || e.role == Role::kCover) });
			}
		}
		if (a_list) {
			*a_list = std::move(entries);
		}
		return out;
	}

	// Whether a record's attached shape (ours, or another mod's rebuild carrying our change) can be
	// recomputed and updated where it is.
	bool CanRefresh(const Modified& a_m)
	{
		if (!a_m.ours || !a_m.skin || a_m.skin->skinPartition.get() != a_m.ours.get()) {
			return false;
		}
		if (a_m.role == Role::kInflate) {
			return !a_m.localPush.empty();
		}
		if (a_m.role == Role::kCullBody) {
			auto* cur = a_m.ours.get();
			auto* org = a_m.original.get();
			if (!org || org == cur || org->numPartitions != cur->numPartitions) {
				return false;
			}
			for (std::uint32_t p = 0; p < cur->numPartitions; ++p) {
				auto& cp = cur->partitions[p];
				auto& op = org->partitions[p];
				if (cp.triangles != op.triangles || !cp.buffData || !op.buffData || !cp.buffData->rawIndexData || !op.buffData->rawIndexData) {
					return false;
				}
			}
			return true;
		}
		return false;
	}

	// Writes a recomputed push into the attached shape: the old push is replaced by the new one.
	bool RefreshPush(Mesh& a_m, Modified& a_mod, float a_maxPush, std::string& a_why)
	{
		auto* part = a_mod.ours.get();
		Layout L;
		if (!BuildLayout(part, L, a_why)) {
			return false;
		}
		L.fullPrec = a_mod.fullPrec;
		if (L.total != a_m.world.size() || L.total != a_mod.localPush.size() || a_m.disp.size() != L.total) {
			a_why = "vertex count changed";
			return false;
		}
		const float      cap = std::max(a_maxPush * 2.0f, 0.01f);
		std::vector<Vec> fresh(L.total);
		for (std::uint32_t mi = 0; mi < L.total; ++mi) {
			const Vec& d = a_m.disp[mi];
			Mat3       inv;
			if (d.Dot(d) <= 1e-8f || mi >= a_m.rot.size() || !a_m.rot[mi].Inverse(inv)) {
				continue;
			}
			Vec         ld = inv.Mul(d);
			const float len = ld.Len();
			if (!std::isfinite(len)) {
				continue;
			}
			fresh[mi] = len > cap ? ld * (cap / len) : ld;
		}
		std::vector<const Block*> uploads;
		if (!UnifySharedCopies(part, L, &fresh, uploads, a_why)) {
			return false;
		}
		// another mod may have rewritten the shape in place meanwhile (morph update without a
		// rebuild): the old push is then gone already and must not be taken off a second time
		const bool oldPresent = CheckPush(part, a_mod.fullPrec, a_mod.samples) != PushPresence::kMissing;
		std::vector<PushSample> samples;
		RenderLock              lock;
		for (auto& blk : L.blocks) {
			for (std::uint32_t l = 0; l < blk.count; ++l) {
				const auto mi = blk.offset + l;
				const Vec  o = oldPresent ? a_mod.localPush[mi] : Vec{};
				const Vec& n = fresh[mi];
				if (o.Dot(o) == 0.0f && n.Dot(n) == 0.0f) {
					continue;
				}
				const Vec before = ReadPos(L, blk, l) - o;
				WritePos(L, blk, l, before + n);
				if (n.Dot(n) > 1e-8f && samples.size() < 128) {
					samples.push_back({ static_cast<std::uint32_t>(&blk - L.blocks.data()), l, before, ReadPos(L, blk, l) });
				}
			}
		}
		// bone weights: the old ones are taken back out, the recomputed ones written
		const bool hadW = a_mod.weights && !a_mod.weights->Empty();
		const bool newW = a_m.weightPatch && !a_m.weightPatch->Empty();
		if (L.hasSkin) {
			if (hadW && a_mod.weights->verts.back() < L.total) {
				ApplyPatchBytes(L, *a_mod.weights, false);
			}
			if (newW && a_m.weightPatch->verts.back() < L.total) {
				ApplyPatchBytes(L, *a_m.weightPatch, true);
			}
		}
		for (auto* blk : uploads) {
			if (!Upload(blk->vertexBuffer, blk->raw, blk->count * L.stride)) {
				a_why = "vertex buffer update failed";
				return false;
			}
		}
		a_mod.localPush = std::move(fresh);
		a_mod.samples = std::move(samples);
		a_mod.weights = newW && L.hasSkin ? a_m.weightPatch : nullptr;
		return true;
	}

	// Writes a recomputed set of hidden triangles into the attached shape.
	bool RefreshCull(Mesh& a_m, Modified& a_mod, std::string& a_why)
	{
		auto* cur = a_mod.ours.get();
		auto* org = a_mod.original.get();
		std::uint32_t total = 0;
		for (std::uint32_t p = 0; p < cur->numPartitions; ++p) {
			total += cur->partitions[p].triangles;
		}
		if (a_m.culled.size() != total) {
			a_why = "triangle count changed";
			return false;
		}
		std::vector<std::pair<std::uint32_t, std::uint32_t>> refs;
		RenderLock lock;
		std::uint32_t t0 = 0;
		for (std::uint32_t p = 0; p < cur->numPartitions; ++p) {
			auto&      cp = cur->partitions[p];
			auto*      idx = cp.buffData->rawIndexData;
			const auto n = cp.triangles * 3u;
			std::memcpy(idx, org->partitions[p].buffData->rawIndexData, n * sizeof(std::uint16_t));
			for (std::uint32_t t = 0; t < cp.triangles; ++t) {
				if (a_m.culled[t0 + t]) {
					idx[t * 3 + 1] = idx[t * 3];
					idx[t * 3 + 2] = idx[t * 3];
					if (refs.size() < 256) {
						refs.push_back({ p, t });
					}
				}
			}
			t0 += cp.triangles;
			if (!Upload(cp.buffData->indexBuffer, idx, n * sizeof(std::uint16_t))) {
				a_why = "index buffer update failed";
				return false;
			}
		}
		a_mod.culledRefs = std::move(refs);
		return true;
	}

	// a_force: rebuild shapes already changed (settings changed / reapply), from their originals.
	// a_refresh: body morphs changed - shapes already changed are recomputed and updated in place.
	// a_early: armor was just taken off - only the hidden body triangles are brought up to date; the
	// normal pass does everything else once things have settled.
	void ProcessActor(RE::FormID a_id, bool a_force, bool a_refresh, bool a_early)
	{
		auto       actor = RE::TESForm::LookupByID<RE::Actor>(a_id);
		const auto cfg = CopySettings();
		const bool loaded = actor && actor->Is3DLoaded();
		if (!loaded || !IsEligible(actor, cfg)) {
			TakeEventReset(a_id);
			RevertActor(a_id, !loaded);
			if (actor && !IsEligible(actor, cfg)) {
				SetStatus(a_id, "off");
			}
			return;
		}
		if (a_early) {
			auto it = g_states.find(a_id);
			if (it == g_states.end() || it->second.mods.empty()) {
				return;
			}
		}
		auto& state = g_states[a_id];
		if (state.busy) {
			state.pending = true;
			state.pendingForce |= a_force;
			return;
		}
		if (!a_early && TakeEventReset(a_id)) {
			state.redos = 0;
			state.retries = 0;
		}

		const auto t0 = std::chrono::steady_clock::now();
		struct QuietScope
		{
			bool prev;
			explicit QuietScope(bool a_q) : prev(t_quiet) { t_quiet = a_q; }
			~QuietScope() { t_quiet = prev; }
		} quiet(a_refresh || a_early);
		const auto morphHash = MorphHash(actor);
		std::vector<std::string> slotLines;
		auto                     cands = Classify(actor, cfg, nullptr, t_quiet ? nullptr : &slotLines);
		if (!t_quiet) {
			// the same pieces handled the same way as last time: only the summary lines are logged
			std::uint64_t sig = cands.size();
			for (auto& line : slotLines) {
				sig = HashMix(sig, std::hash<std::string>{}(line));
			}
			for (auto& c : cands) {
				sig = HashMix(sig, std::hash<std::string_view>{}(c.geom->name.c_str()) ^ static_cast<std::uint64_t>(c.role));
			}
			auto [logged, added] = g_loggedShapes.try_emplace(a_id, sig);
			if (added || logged->second != sig || (a_force && actor->IsPlayerRef())) {
				logged->second = sig;
				for (auto& line : slotLines) {
					logger::info("{}", line);
				}
			} else {
				t_quiet = true;  // until this pass ends
			}
		}
		if (a_early && std::none_of(state.mods.begin(), state.mods.end(), [&](const Modified& m) {
				return m.role == Role::kCullBody && std::any_of(cands.begin(), cands.end(), [&](const Candidate& c) { return c.geom == m.geom.get(); });
			})) {
			return;  // the body itself was swapped (or hides nothing): left to the normal pass
		}

		// Records for shapes that are gone (unequipped) are dropped; shapes that are still
		// attached but should no longer be changed are restored.
		std::vector<Modified> keep;
		for (auto& m : state.mods) {
			auto it = std::find_if(cands.begin(), cands.end(), [&](const Candidate& c) { return c.geom == m.geom.get(); });
			if (it == cands.end()) {
				// unequipped, or still worn but set to Off (or excluded): put the shape back as it was
				RevertMod(m);
				BuryMod(m);
				continue;
			}
			const bool weightsOnly = it->role == Role::kCover && it->weights;  // hide-body piece with matched bone weights
			const bool wanted = (Modifies(it->role) && (it->role != Role::kCullBody || cfg.cullEnabled) && (it->role != Role::kInflate || cfg.inflateEnabled)) ||
			                    weightsOnly;
			if (!wanted || a_force) {
				RevertMod(m);  // forced rebuilds start from the original again
				Bury(m.ours);
				if (!wanted) {
					BuryMod(m);
					continue;
				}
			}
			keep.push_back(m);
		}
		state.mods = std::move(keep);

		auto job = std::make_shared<Job>();
		job->actor = a_id;
		job->generation = state.generation = NextGeneration();
		job->cfg = cfg;
		job->refresh = a_refresh;
		job->quiet = t_quiet;
		job->early = a_early;
		{
			// which shapes hide the body: when this changes (a piece equipped or removed), the
			// hidden area is recomputed even though the body itself is unchanged
			std::vector<std::uintptr_t> covers;
			for (auto& c : cands) {
				if (c.role == Role::kCover) {
					covers.push_back(reinterpret_cast<std::uintptr_t>(c.geom));
				}
			}
			std::sort(covers.begin(), covers.end());
			std::uint64_t sig = 1469598103934665603ull;
			for (auto v : covers) {
				sig = (sig ^ v) * 1099511628211ull;
			}
			job->coverSig = sig;
			// painted keep-visible masks of the pieces that hide the body
			std::set<const RE::TESForm*> items;
			for (auto& c : cands) {
				if (c.role == Role::kCover && c.item) {
					items.insert(c.item);
				}
			}
			std::string bodyName;
			BodyId      bodyId;
			for (auto& c : cands) {
				if (c.role == Role::kCullBody) {
					bodyName = c.geom->name.c_str();
					bodyId = BodyIdOf(c.geom);
					break;
				}
			}
			for (auto* it : items) {
				auto k = ResolveKeep(it, bodyName, bodyId);
				if (!k.has && k.others && !t_quiet) {
					logger::info("  '{}': painted masks exist only for other '{}' bodies (this one: {} vertices, {} triangles) - not used",
						it->GetName(), bodyName, bodyId.count, bodyId.tris);
				}
				if (k.has && !k.keep.empty()) {
					job->keepCount = k.count;
					job->keep.insert(k.keep.begin(), k.keep.end());
					for (auto v : k.keep) {
						job->coverSig = (job->coverSig ^ v) * 1099511628211ull;
					}
				}
			}
		}
		std::uint32_t toChange = 0, alreadyDone = 0, foreign = 0, refreshing = 0;
		for (auto& c : cands) {
			if (c.role == Role::kCullBody && !cfg.cullEnabled) {
				c.role = Role::kReference;  // still the body surface for inflation
			}
			if (c.role == Role::kInflate && !cfg.inflateEnabled) {
				continue;
			}
			auto* mod = FindMod(state, c.geom);
			if (a_early && !(c.role == Role::kCover || (c.role == Role::kCullBody && mod))) {
				continue;  // only the body already changed and what covers it
			}
			auto skin = c.geom->GetGeometryRuntimeData().skinInstance.get();
			auto current = skin->skinPartition.get();
			RE::NiSkinPartition*    base = current;
			const std::vector<Vec>* minus = nullptr;     // push already in the shape, taken off when reading
			const Modified*         restoreIdx = nullptr;  // culled shape read with its hidden triangles put back
			bool                    refreshThis = false;
			bool                    matchThis = false;  // compute new bone weights for it
			Role                    role = c.role;
			if (c.role == Role::kCover && c.weights) {
				// a hide-body piece: only its bone weights change. Done once; a rebuild by another mod
				// gets them back from Verify.
				matchThis = !a_early && (!mod || current == mod->original.get());
			}
			if (Modifies(c.role)) {
				if (mod) {
					if (current == mod->ours.get()) {
						// after an early pass the covers may be the same ones, but their morphs weren't in place yet
						const bool coversChanged = c.role == Role::kCullBody &&
						                           (mod->coverSig != job->coverSig || (mod->provisional && !a_early));
						if ((a_refresh || coversChanged) && mod->role == c.role && CanRefresh(*mod)) {
							refreshThis = true;
							if (c.role == Role::kInflate) {
								RestorePushIfLost(*mod);  // read below with the push taken off
								minus = &mod->localPush;
							} else {
								restoreIdx = mod;
							}
						} else {
							++alreadyDone;  // changed earlier and still ours: nothing to do
							if (!a_early && c.role == Role::kCullBody && CanRefresh(*mod)) {
								role = Role::kReference;  // still the body surface for pushing other pieces
								restoreIdx = mod;
							} else {
								continue;
							}
						}
					} else
					if (current == mod->original.get()) {
						base = current;  // restored for a forced rebuild
					} else {
						++foreign;  // replaced by another mod since: leave it alone
						logger::info("  '{}' was replaced by another mod - left unchanged", c.geom->name.c_str());
						continue;
					}
				}
			} else if (mod && current == mod->ours.get()) {
				if (mod->role == Role::kCullBody && CanRefresh(*mod)) {
					restoreIdx = mod;  // the current shape, hidden triangles put back while reading
				} else if (mod->role != Role::kCover) {
					base = mod->original.get();  // use the unchanged shape as reference/cover
				}
				// a hide-body piece with matched weights keeps its positions: read as attached (its own
				// weights are put back in the copy below)
			}
			bool matchRegion = false;  // crotch body weights only
			if (role == Role::kInflate && c.weights) {
				matchThis = true;
			} else if (role == Role::kInflate && cfg.crotchWeights) {
				matchThis = true;
				matchRegion = true;
			}
			// bone weights this plugin wrote into the shape being read: read with the shape's own
			const WeightPatch* skinOrig = mod && mod->weights && base == mod->ours.get() ? mod->weights.get() : nullptr;
			RawShape    raw;
			std::string why;
			bool        ok = false;
			{
				IndexRestore restore(restoreIdx);
				ok = Capture(c.geom, base, role, raw, why, minus, skinOrig);
			}
			if (!ok) {
				logger::info("  skipped '{}': {}", c.geom->name.c_str(), why);
				continue;
			}
			raw.refresh = refreshThis;
			raw.torsoCover = c.torso && role == Role::kCover;
			raw.matchWeights = matchThis;
			raw.matchRegion = matchRegion;
			if (Modifies(role) || matchThis) {
				++toChange;
				refreshing += refreshThis ? 1 : 0;
			}
			job->raws.push_back(std::move(raw));
		}
		if (std::any_of(job->raws.begin(), job->raws.end(), [](auto& r) { return r.matchWeights; })) {
			for (auto& r : job->raws) {
				if (r.role == Role::kReference || r.role == Role::kCullBody) {
					r.wantWeights = true;  // the body's weights are what pieces are matched to
				}
			}
		}

		if (morphHash && !a_early) {
			state.morphHash = morphHash;
		}
		if (toChange == 0) {
			if (a_refresh || a_early) {
				return;
			}
			if (alreadyDone == 0) {
				SetStatus(a_id, foreign ? "shapes replaced by another mod - left unchanged" : "nothing to change");
			}
			return;
		}
		state.busy = true;
		state.jobGeneration = job->generation;
		const auto snapMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		if (a_refresh) {
			logger::info("{:08X} '{}': body morphs changed - {} shape(s) recomputed ({} captured in {:.1f} ms)", a_id, actor->GetDisplayFullName(),
				refreshing, job->raws.size(), snapMs);
		} else {
			logger::info("{:08X} '{}': {} shapes copied in {:.1f} ms ({} to change)", a_id, actor->GetDisplayFullName(), job->raws.size(), snapMs,
				toChange);
		}

		std::thread([job]() {
			t_quiet = job->quiet;
			const auto                 t1 = std::chrono::steady_clock::now();
			// decode the copies taken on the main thread
			job->meshes.reserve(job->raws.size());
			for (auto& raw : job->raws) {
				Mesh        mesh;
				std::string why;
				bool        ok = false;
				try {
					ok = Decode(raw, mesh, why);
				} catch (const std::exception& e) {
					why = e.what();
				}
				if (ok) {
					job->meshes.push_back(std::move(mesh));
				} else {
					logger::info("  skipped '{}': {}", raw.name, why);
				}
			}
			job->raws.clear();
			job->raws.shrink_to_fit();
			const auto decodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
			std::vector<std::uint32_t> covers, refs, fillers;
			const auto                 notSurface = SplitNames(job->cfg.notSurfaceNames);
			// identical copies of a body shape (an outfit attached for two slots) are used once as surface
			std::unordered_set<std::uint64_t> surfaceSeen;
			std::uint32_t                     surfaceDupes = 0;
			for (std::uint32_t i = 0; i < job->meshes.size(); ++i) {
				auto r = job->meshes[i].role;
				if (r == Role::kCover) {
					covers.push_back(i);
				}
				if (r == Role::kReference || r == Role::kCullBody) {
					// genital / anus shapes and the like: still hidden under covers (their own role),
					// but pieces are not pushed out of them and take no bone weights from them
					if (NameMatches(job->meshes[i].name.c_str(), notSurface)) {
						if (!t_quiet) {
							logger::info("  '{}': not used as body surface (NotBodySurfaceNames)", job->meshes[i].name);
						}
						if (surfaceSeen.insert(HashMesh(job->meshes[i]) ^ 0x46494C4Cull).second) {
							fillers.push_back(i);
						}
						continue;
					}
					if (!surfaceSeen.insert(HashMesh(job->meshes[i])).second) {
						++surfaceDupes;
						continue;
					}
					refs.push_back(i);
				}
			}
			if (surfaceDupes && !t_quiet) {
				logger::info("  {} identical copies of body shapes used once as body surface", surfaceDupes);
			}
			// the openings those shapes leave in the body: closed with a lid for pushing (only when
			// something is pushed out at all)
			if (job->cfg.fillBodyHoles && !fillers.empty() &&
				std::any_of(job->meshes.begin(), job->meshes.end(), [](const Mesh& a_m) { return a_m.role == Role::kInflate; })) {
				AddHolePatches(job->meshes, refs, fillers);
			}
			// Results only depend on the shapes and settings, so identical inputs are served from the
			// cache: redoing a shape another mod rebuilt then takes milliseconds.
			const auto& c = job->cfg;
			const std::uint64_t cfgHash = HashFloats({ c.coverDistance, c.cullMargin, c.clearance, c.inflateSearch, c.smoothRadius, c.maxPush,
				c.maxDepth, c.matchBones ? 1.0f : 0.0f, c.handsFeetSeparate ? 1.0f : 0.0f, c.hfClearance, c.hfMaxPush, c.hfMaxDepth,
				c.limbCoverDistance, c.gapMargin, 7.0f, static_cast<float>(c.pushStyle), c.fillBodyHoles ? 1.0f : 0.0f, c.crotchWeights ? 1.0f : 0.0f });
			std::uint64_t coverHash = cfgHash, refHash = cfgHash;
			for (auto i : covers) {
				coverHash = HashMix(coverHash, HashMesh(job->meshes[i]) ^ (job->meshes[i].torsoCover ? 0x5bd1e995ull : 0ull));
			}
			{
				std::vector<std::uint32_t> keepSorted(job->keep.begin(), job->keep.end());
				std::sort(keepSorted.begin(), keepSorted.end());
				std::uint64_t kh = job->keepCount;
				for (auto v : keepSorted) {
					kh = HashMix(kh, v);
				}
				coverHash = HashMix(coverHash, kh);
			}
			for (auto i : refs) {
				refHash = HashMix(refHash, HashMesh(job->meshes[i]));
			}
			std::vector<RefData> refData;  // built on first use
			std::uint32_t        fromCache = 0;
			for (std::uint32_t i = 0; i < job->meshes.size(); ++i) {
				auto& m = job->meshes[i];
				if (!Modifies(m.role) && !(m.role == Role::kCover && m.matchWeights)) {
					continue;
				}
				const auto ts = std::chrono::steady_clock::now();
				auto       key = HashMix(HashMesh(m) ^ static_cast<std::uint64_t>(m.role), m.role == Role::kCullBody ? coverHash : refHash);
				if (m.matchWeights) {
					key = HashMix(key, WeightSettingsHash(job->cfg) ^ (m.matchRegion ? 0x43524F5443480001ull : 0ull));
				}
				if (CacheGet(key, m)) {
					++fromCache;
					m.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts).count();
					continue;
				}
				try {
					if (m.role == Role::kCullBody) {
						ComputeCull(job->meshes, i, covers, job->cfg, &job->keep, job->keepCount);
					} else {
						if (m.role == Role::kInflate) {
							if (refData.empty()) {
								refData.resize(job->meshes.size());
								for (auto r : refs) {
									refData[r] = BuildRefData(job->meshes[r]);
								}
								FinishPatchRefData(job->meshes, refData);
							}
							ComputeInflate(job->meshes, i, refs, job->cfg, refData);
						}
						ComputeWeights(job->meshes, i, refs, job->cfg, fillers);
					}
					CachePut(key, m);
				} catch (const std::exception& e) {
					logger::error("  compute failed for '{}': {}", m.name, e.what());
					m.changed = 0;
				}
				m.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts).count();
			}
			const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
			if (!job->refresh) {
				logger::info("{:08X}: decoded in {:.1f} ms, computed in {:.1f} ms in the background{}", job->actor, decodeMs, ms - decodeMs,
					fromCache ? std::format(" ({} shapes from cache)", fromCache) : "");
			}
			QueueFinished(job);
		}).detach();
	}

	void FinishJob(std::shared_ptr<Job> a_job)
	{
		auto found = g_states.find(a_job->actor);
		if (found == g_states.end() || !found->second.busy || found->second.jobGeneration != a_job->generation) {
			return;  // computed for a record dropped meanwhile (another save was loaded)
		}
		auto& state = found->second;
		state.busy = false;
		auto actor = RE::TESForm::LookupByID<RE::Actor>(a_job->actor);
		const bool stale = state.generation != a_job->generation || !actor || !actor->Is3DLoaded();
		if (!stale) {
			std::uint32_t culled = 0, inflated = 0, shapes = 0, failed = 0, refreshed = 0, moved = 0;
			bool          replaced = false;
			for (auto& m : a_job->meshes) {
				if (m.refresh && Modifies(m.role)) {
					auto* mod = FindMod(state, m.geom.get());
					if (!mod || m.skin->skinPartition.get() != m.expected || mod->ours.get() != m.expected) {
						++moved;  // rebuilt again meanwhile: the stored push was put back; the next refresh redoes it
						continue;
					}
					std::string why;
					const bool  ok = m.role == Role::kInflate ? RefreshPush(m, *mod, a_job->cfg.maxPush, why) : RefreshCull(m, *mod, why);
					if (!ok) {
						logger::warn("  '{}' not updated: {}", m.name, why);
						++failed;
						continue;
					}
					if (m.role == Role::kInflate) {
						PublishMod(*mod);
					} else {
						mod->coverSig = a_job->coverSig;
						mod->provisional = a_job->early;
					}
					++refreshed;
					++shapes;
					(m.role == Role::kCullBody ? culled : inflated) += m.changed;
					continue;
				}
				const bool weightsOnly = m.role == Role::kCover;  // hide-body piece: only bone weights change
				if ((!Modifies(m.role) && !weightsOnly) || (m.changed == 0 && m.weightChanged == 0)) {
					continue;
				}
				std::string why;
				if (!ApplyMesh(m, a_job->cfg.maxPush, why)) {
					logger::warn("  '{}' not changed: {}", m.name, why);
					++failed;
					replaced |= m.skin->skinPartition.get() != m.expected;
					continue;
				}
				auto* mod = FindMod(state, m.geom.get());
				if (!mod) {
					state.mods.push_back({});
					mod = &state.mods.back();
					mod->geom = m.geom;
					mod->skin = m.skin;
					mod->original = m.base;
				}
				Bury(mod->ours);
				mod->ours = m.skin->skinPartition;
				mod->role = m.role;
				mod->fullPrec = m.fullPrec;
				mod->adopted = false;
				mod->culledRefs = m.culledRefs;
				mod->coverSig = a_job->coverSig;
				mod->provisional = a_job->early;
				mod->samples = m.samples;
				mod->localPush = std::move(m.localPush);
				mod->inPlace = false;
				mod->weights = m.weightPatch;
				PublishMod(*mod);
				++shapes;
				(m.role == Role::kCullBody ? culled : inflated) += m.changed;
				const auto weightText = m.weightChanged ? std::format(", bone weights matched on {} vertices", m.weightChanged) : std::string();
				if (a_job->quiet) {
					continue;  // the summary below says it
				}
				if (weightsOnly) {
					logger::info("  '{}': bone weights matched on {} vertices ({:.0f} ms)", m.name, m.weightChanged, m.ms);
				} else {
					logger::info("  '{}': {} {}{} ({:.0f} ms)", m.name, m.changed, m.role == Role::kCullBody ? "triangles hidden" : "vertices pushed out", weightText, m.ms);
				}
			}
			auto text = std::format("{} body triangles hidden, {} vertices pushed out ({} shapes{})", culled, inflated, shapes,
				failed ? std::format(", {} failed - see log", failed) : "");
			if (a_job->refresh) {
				logger::info("{:08X}: updated for the new body shape: {}{}", a_job->actor, text,
					moved ? std::format(", {} rebuilt meanwhile (redone on the next update)", moved) : "");
				if (refreshed == shapes) {
					SetStatus(a_job->actor, text);
				}
			} else {
				SetStatus(a_job->actor, text);
				logger::info("{:08X}: {}{}", a_job->actor, a_job->early ? "quick update: " : "", text);
			}
			if (shapes > refreshed) {
				ScheduleVerify(a_job->actor);
			}
			SetTracked(a_job->actor, !state.mods.empty());
			if (replaced && state.retries < 3) {
				++state.retries;  // morphs were still being applied: try again once they settle
				logger::info("{:08X}: shapes were replaced by another mod while computing - retrying ({}/3)", a_job->actor, state.retries);
				state.pending = true;
			} else if (!replaced) {
				state.retries = 0;
			}
		}
		if (state.pending) {
			const bool force = state.pendingForce;
			state.pending = state.pendingForce = false;
			Schedule(a_job->actor, state.retries ? 1500 : 200, force);
		} else if (stale && state.mods.empty()) {
			g_states.erase(found);  // unloaded or switched off while computing
		}
	}

	// ---------------------------------------------------------------- scheduling

	// True when the shape another mod attached still contains our change.
	bool Retained(const Modified& a_m, RE::NiSkinPartition* a_cur)
	{
		if (a_m.role == Role::kCullBody) {
			for (auto [p, t] : a_m.culledRefs) {
				if (p >= a_cur->numPartitions) {
					return false;
				}
				auto& part = a_cur->partitions[p];
				if (t >= part.triangles || !part.buffData || !part.buffData->rawIndexData) {
					return false;
				}
				const auto* i = part.buffData->rawIndexData + t * 3;
				if (!(i[0] == i[1] && i[1] == i[2])) {
					return false;
				}
			}
			return true;
		}
		Layout      L;
		std::string why;
		if (!BuildLayout(a_cur, L, why)) {
			return false;
		}
		L.fullPrec = a_m.fullPrec;
		int kept = 0, total = 0;
		for (auto& smp : a_m.samples) {
			if (smp.block >= L.blocks.size() || smp.local >= L.blocks[smp.block].count) {
				return false;
			}
			const Vec c = ReadPos(L, L.blocks[smp.block], smp.local);
			++total;
			if ((c - smp.after).Len() < (c - smp.before).Len()) {
				++kept;
			}
		}
		return total == 0 || kept * 2 > total;
	}

	// Main thread, a few times after each change: another mod (e.g. body morphs) may rebuild a
	// shape we changed. Its rebuild is adopted when it kept our change, otherwise the shape is redone
	// from that rebuild. Limited, so it cannot turn into an update loop.
	void Verify(RE::FormID a_id)
	{
		auto it = g_states.find(a_id);
		if (it == g_states.end() || it->second.busy) {
			return;
		}
		if (auto actor = RE::TESForm::LookupByID<RE::Actor>(a_id); !actor || !actor->Is3DLoaded()) {
			RevertActor(a_id, true);  // unloaded: the mesh copies are let go
			if (actor) {
				Schedule(a_id, 1500);  // in case the 3D is only being rebuilt
			}
			return;
		}
		auto&         st = it->second;
		bool          redo = false;
		std::uint32_t inPlaceCount = 0;
		std::uint32_t keptCount = 0;
		std::uint32_t rewrittenCount = 0;
		if (TakeMorphReset(a_id)) {
			st.redos = 0;
		}
		for (auto m = st.mods.begin(); m != st.mods.end();) {
			auto* cur = m->skin->skinPartition.get();
			if (cur == m->ours.get()) {
				// same shape object, but its vertices may have been rewritten in place without our push
				const bool pushBack = RestorePushIfLost(*m);
				const bool weightsBack = RestoreWeightsIfLost(*m);
				if (pushBack || weightsBack) {
					++rewrittenCount;
				}
				++m;
				continue;
			}
			if (cur && cur != m->original.get() && Retained(*m, cur) && (m->role != Role::kCullBody || ReuploadIndices(cur))) {
				if (m->role == Role::kInflate && g_cbWorks) {
					++keptCount;  // RaceMenu rebuilt it with the push added by the callback
				} else {
					logger::info("  '{}': rebuilt by another mod with our change kept", m->geom->name.c_str());
				}
				m->ours.reset(cur);
				m->adopted = true;
				if (m->role == Role::kInflate && !m->localPush.empty()) {
					// samples of the adopted shape, so an in-place rewrite of it is noticed later
					m->samples = SampleAfterPush(cur, m->fullPrec, m->localPush);
				}
				RestoreWeightsIfLost(*m);  // a rebuild keeps the push but may bring the piece's own weights back
				PublishMod(*m);
				++m;
				continue;
			}
			if (cur && cur != m->original.get() && m->role == Role::kInflate && !m->localPush.empty()) {
				std::string why;
				if (PushInPlace(cur, m->fullPrec, m->localPush, 1.0f, why)) {
					if (!m->inPlace) {
						Bury(m->ours);  // our own copy is no longer attached
					}
					m->ours.reset(cur);
					m->inPlace = true;
					m->adopted = false;
					m->samples = SampleAfterPush(cur, m->fullPrec, m->localPush);
					RestoreWeightsIfLost(*m);
					PublishMod(*m);
					++inPlaceCount;
					++m;
					continue;
				}
				logger::info("  '{}': could not reapply in place ({})", m->geom->name.c_str(), why);
			}
			logger::info("  '{}': rebuilt by another mod without our change", m->geom->name.c_str());
			BuryMod(*m);
			m = st.mods.erase(m);
			redo = true;
		}
		if (keptCount || inPlaceCount || rewrittenCount) {
			ScheduleRefresh(a_id);  // a rebuild usually means new morphs (script tools, RaceMenu sliders)
		}
		if (rewrittenCount) {
			static std::atomic<int> logged{ 0 };
			const int               n = logged.fetch_add(1);
			if (n < 10 || n % 100 == 0) {
				logger::info("{:08X}: push put back on {} shape(s) another mod rewrote in place (body morph update without a rebuild){}", a_id,
					rewrittenCount, n == 9 ? " - further cases are logged every 100th time" : "");
			}
		}
		if (keptCount) {
			logger::info("{:08X}: {} shape(s) rebuilt by RaceMenu with the push included ({} added in its rebuilds so far)", a_id, keptCount,
				g_cbAdded.load());
		}
		if (inPlaceCount) {
			logger::info("{:08X}: push reapplied to {} shape(s) rebuilt by another mod", a_id, inPlaceCount);
		}
		if (redo) {
			const auto now = std::chrono::steady_clock::now();
			if (now - st.lastRedo > 5s && st.redos >= 4) {
				st.redos = 0;  // a later, separate rebuild (e.g. a morph update): allowed again
			}
			if (st.redos < 4 && now - st.lastRedo > 1s) {
				++st.redos;
				st.lastRedo = now;
				logger::info("{:08X}: redoing the rebuilt shapes ({}/4)", a_id, st.redos);
				Schedule(a_id, 300);
			} else if (st.redos >= 4) {
				logger::warn("{:08X}: shapes keep being rebuilt by another mod - trying again in a few seconds", a_id);
			}
		}
	}

	// Actors with changed shapes (any thread). Used by the events that can make another mod rebuild
	// shapes: equipping, closing inventory-type menus, OBody's morph update and 3D updates.
	std::mutex           g_trackedLock;
	std::set<RE::FormID> g_tracked;

	void SetTracked(RE::FormID a_id, bool a_tracked)
	{
		std::scoped_lock l(g_trackedLock);
		if (a_tracked) {
			g_tracked.insert(a_id);
		} else {
			g_tracked.erase(a_id);
		}
	}

	bool IsTracked(RE::FormID a_id)
	{
		std::scoped_lock l(g_trackedLock);
		return g_tracked.contains(a_id);
	}

	std::vector<RE::FormID> TrackedActors()
	{
		std::scoped_lock l(g_trackedLock);
		return { g_tracked.begin(), g_tracked.end() };
	}
}
