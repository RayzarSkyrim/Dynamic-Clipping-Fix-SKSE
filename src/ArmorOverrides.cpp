// Per-armor / per-shape modes, on/off toggles and painted keep-visible masks: the shared JSON file and the per-save layer.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	// The mask stored for exactly this body (or an older mask of the same size, which it replaces).
	KeepMask* FindMask(std::vector<KeepMask>& a_list, const BodyId& a_b)
	{
		for (auto& m : a_list) {
			if (m.Same(a_b)) {
				return &m;
			}
		}
		for (auto& m : a_list) {
			if (m.Fits(a_b)) {
				return &m;
			}
		}
		return nullptr;
	}

	void PutMask(std::vector<KeepMask>& a_list, KeepMask a_m)
	{
		if (auto* m = FindMask(a_list, a_m.id)) {
			*m = std::move(a_m);
		} else {
			a_list.push_back(std::move(a_m));
		}
	}

	void EraseMask(std::map<std::string, std::vector<KeepMask>>& a_keep, const std::string& a_body, const BodyId& a_b)
	{
		auto it = a_keep.find(a_body);
		if (it == a_keep.end()) {
			return;
		}
		std::erase_if(it->second, [&](const KeepMask& m) { return m.Fits(a_b); });
		if (it->second.empty()) {
			a_keep.erase(it);
		}
	}

	bool EmptyOverride(const ArmorOverride& a_o)
	{
		return !a_o.mode && a_o.shapes.empty() && !a_o.enabled && a_o.shapeEnabled.empty() && a_o.keep.empty() && !a_o.weights &&
		       a_o.shapeWeights.empty();
	}

	// "0-5,9,12-20"
	std::string RangesToText(const std::vector<std::uint32_t>& a_sorted)
	{
		std::string out;
		for (std::size_t i = 0; i < a_sorted.size();) {
			std::size_t j = i;
			while (j + 1 < a_sorted.size() && a_sorted[j + 1] == a_sorted[j] + 1) {
				++j;
			}
			out += std::format("{}{}", out.empty() ? "" : ",", a_sorted[i]);
			if (j > i) {
				out += std::format("-{}", a_sorted[j]);
			}
			i = j + 1;
		}
		return out;
	}

	std::vector<std::uint32_t> TextToRanges(const std::string& a_text)
	{
		std::vector<std::uint32_t> out;
		std::size_t                pos = 0;
		while (pos < a_text.size()) {
			auto comma = a_text.find(',', pos);
			if (comma == std::string::npos) {
				comma = a_text.size();
			}
			const std::string part = a_text.substr(pos, comma - pos);
			try {
				if (auto dash = part.find('-'); dash != std::string::npos) {
					const auto a = static_cast<std::uint32_t>(std::stoul(part.substr(0, dash)));
					const auto b = static_cast<std::uint32_t>(std::stoul(part.substr(dash + 1)));
					for (std::uint32_t v = a; v <= b && v - a < 1000000; ++v) {
						out.push_back(v);
					}
				} else if (!part.empty()) {
					out.push_back(static_cast<std::uint32_t>(std::stoul(part)));
				}
			} catch (...) {
			}
			pos = comma + 1;
		}
		std::sort(out.begin(), out.end());
		out.erase(std::unique(out.begin(), out.end()), out.end());
		return out;
	}

	std::mutex                                g_ovLock;
	std::map<RE::FormID, ArmorOverride>       g_overrides;  // save layer
	std::map<std::string, ArmorOverride>      g_shared;     // shared layer
	std::atomic<bool>                         g_editShared{ false };  // menu: which layer edits go to
	std::map<std::string, SharedActor>        g_sharedActorRefs;
	std::map<std::string, SharedActor>        g_sharedActorBases;

	std::string FormKey(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return {};
		}
		auto* file = a_form->GetFile(0);
		if (!file) {
			return {};  // created in game: no stable key, this save only
		}
		return std::format("{}|{:06X}", file->GetFilename(), a_form->GetLocalFormID());
	}

	// "(FE6ED815)" -> "(Some Plugin.esp|00D815)" for every resolvable 8-digit form ID in parentheses.
	std::string NormalizeShapeName(const std::string& a_raw)
	{
		std::string out;
		out.reserve(a_raw.size());
		for (std::size_t i = 0; i < a_raw.size();) {
			if (a_raw[i] == '(' && i + 9 < a_raw.size() && a_raw[i + 9] == ')' &&
				std::all_of(a_raw.begin() + i + 1, a_raw.begin() + i + 9, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; })) {
				const auto id = static_cast<RE::FormID>(std::stoul(a_raw.substr(i + 1, 8), nullptr, 16));
				if (auto* form = RE::TESForm::LookupByID(id); form && form->GetFile(0)) {
					out += "(" + FormKey(form) + ")";
					i += 10;
					continue;
				}
			}
			out += a_raw[i++];
		}
		return out;
	}

	const RE::TESForm* TemplateOf(const RE::TESForm* a_item)
	{
		auto* armor = a_item ? a_item->As<RE::TESObjectARMO>() : nullptr;
		return armor ? armor->templateArmor : nullptr;
	}

	// caller holds g_ovLock
	const ArmorOverride* SharedFor(const RE::TESForm* a_item, bool& a_viaTemplate)
	{
		a_viaTemplate = false;
		if (auto it = g_shared.find(FormKey(a_item)); it != g_shared.end()) {
			return &it->second;
		}
		if (auto* t = TemplateOf(a_item)) {
			if (auto it = g_shared.find(FormKey(t)); it != g_shared.end()) {
				a_viaTemplate = true;
				return &it->second;
			}
		}
		return nullptr;
	}

	Resolved SharedShapeLocked(const RE::TESForm* a_item, const std::string& a_shape)
	{
		bool viaT = false;
		if (auto* sh = SharedFor(a_item, viaT)) {
			if (auto it = sh->shapes.find(a_shape); it != sh->shapes.end()) {
				return { it->second, viaT ? Source::kSharedTemplate : Source::kShared };
			}
		}
		return {};
	}

	Resolved SharedArmorLocked(const RE::TESForm* a_item)
	{
		bool viaT = false;
		if (auto* sh = SharedFor(a_item, viaT); sh && sh->mode) {
			return { *sh->mode, viaT ? Source::kSharedTemplate : Source::kShared };
		}
		return {};
	}

	ResolvedOn SharedShapeOnLocked(const RE::TESForm* a_item, const std::string& a_shape)
	{
		bool viaT = false;
		if (auto* sh = SharedFor(a_item, viaT)) {
			if (auto it = sh->shapeEnabled.find(a_shape); it != sh->shapeEnabled.end()) {
				return { it->second, viaT ? Source::kSharedTemplate : Source::kShared };
			}
		}
		return {};
	}

	ResolvedOn SharedArmorOnLocked(const RE::TESForm* a_item)
	{
		bool viaT = false;
		if (auto* sh = SharedFor(a_item, viaT); sh && sh->enabled) {
			return { *sh->enabled, viaT ? Source::kSharedTemplate : Source::kShared };
		}
		return {};
	}

	ResolvedOn ResolveShapeOn(const RE::TESForm* a_item, const std::string& a_shape)
	{
		std::scoped_lock l(g_ovLock);
		if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
			if (auto sit = it->second.shapeEnabled.find(a_shape); sit != it->second.shapeEnabled.end()) {
				return { sit->second, Source::kSave };
			}
		}
		return SharedShapeOnLocked(a_item, a_shape);
	}

	ResolvedOn ResolveArmorOn(const RE::TESForm* a_item)
	{
		std::scoped_lock l(g_ovLock);
		if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end() && it->second.enabled) {
			return { *it->second.enabled, Source::kSave };
		}
		return SharedArmorOnLocked(a_item);
	}

	OwnWeights PieceWeights(const RE::TESForm* a_item)
	{
		std::scoped_lock l(g_ovLock);
		if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end() && it->second.weights) {
			return { it->second.weights, Source::kSave };
		}
		bool viaT = false;
		if (auto* sh = SharedFor(a_item, viaT); sh && sh->weights) {
			return { sh->weights, viaT ? Source::kSharedTemplate : Source::kShared };
		}
		return {};
	}

	OwnWeights ShapeWeights(const RE::TESForm* a_item, const std::string& a_shape)
	{
		std::scoped_lock l(g_ovLock);
		if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
			if (auto sit = it->second.shapeWeights.find(a_shape); sit != it->second.shapeWeights.end()) {
				return { sit->second, Source::kSave };
			}
		}
		bool viaT = false;
		if (auto* sh = SharedFor(a_item, viaT)) {
			if (auto sit = sh->shapeWeights.find(a_shape); sit != sh->shapeWeights.end()) {
				return { sit->second, viaT ? Source::kSharedTemplate : Source::kShared };
			}
		}
		return {};
	}

	ResolvedWeights ResolveWeights(const RE::TESForm* a_item, const std::string& a_shape, bool a_global)
	{
		if (!a_item) {
			return { a_global, Source::kDefault, 0 };
		}
		if (auto s = ShapeWeights(a_item, a_shape); s.on) {
			return { *s.on, s.source, 2 };
		}
		if (auto p = PieceWeights(a_item); p.on) {
			return { *p.on, p.source, 1 };
		}
		return { a_global, Source::kDefault, 0 };
	}

	// The piece's mask for this body (name and build); this save's mask wins over the shared one.
	ResolvedKeep ResolveKeep(const RE::TESForm* a_item, const std::string& a_body, const BodyId& a_id)
	{
		std::scoped_lock l(g_ovLock);
		ResolvedKeep     r;
		std::vector<BodyId> seen;
		auto             note = [&](const std::vector<KeepMask>& a_list) {
            for (auto& m : a_list) {
                if (!m.Fits(a_id) && std::none_of(seen.begin(), seen.end(), [&](const BodyId& b) { return m.Same(b); })) {
                    seen.push_back(m.id);
                }
            }
		};
		auto take = [&](const std::vector<KeepMask>& a_list, Source a_src) {
			for (auto& m : a_list) {
				if (!r.has && m.Fits(a_id)) {
					r.has = true;
					r.count = m.id.count;
					r.keep = m.verts;
					r.source = a_src;
				}
			}
			note(a_list);
		};
		if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
			if (auto k = it->second.keep.find(a_body); k != it->second.keep.end()) {
				take(k->second, Source::kSave);
			}
		}
		bool viaT = false;
		if (auto* sh = SharedFor(a_item, viaT)) {
			if (auto k = sh->keep.find(a_body); k != sh->keep.end()) {
				take(k->second, viaT ? Source::kSharedTemplate : Source::kShared);
			}
		}
		r.others = static_cast<std::uint32_t>(seen.size());
		return r;
	}

	// Main thread: identity of an attached body shape, unaffected by morphs and by our culling.
	BodyId BodyIdOf(RE::BSGeometry* a_geom)
	{
		BodyId id;
		if (!a_geom) {
			return id;
		}
		auto* skin = a_geom->GetGeometryRuntimeData().skinInstance.get();
		auto* part = skin ? skin->skinPartition.get() : nullptr;
		if (!part) {
			return id;
		}
		std::uint64_t h = 1469598103934665603ull;
		auto          mix = [&](std::uint64_t v) { h = (h ^ v) * 1099511628211ull; };
		id.count = part->vertexCount;
		mix(part->numPartitions);
		for (std::uint32_t p = 0; p < part->numPartitions; ++p) {
			auto& pp = part->partitions[p];
			id.tris += pp.triangles;
			mix(pp.triangles);
			mix(pp.vertices);
			mix(pp.numBones);
			for (std::uint32_t b = 0; pp.bones && b < pp.numBones; ++b) {
				mix(pp.bones[b]);
			}
		}
		if (skin->skinData && skin->bones) {
			const auto nb = skin->skinData->GetBoneCount();
			mix(nb);
			for (std::uint32_t b = 0; b < nb; ++b) {
				if (auto* bone = skin->bones[b]) {
					for (const char* c = bone->name.c_str(); c && *c; ++c) {
						mix(static_cast<std::uint8_t>(*c));
					}
				}
				mix(0xFF);
			}
		}
		id.sig = h ? h : 1;
		return id;
	}

	Resolved ResolveShape(const RE::TESForm* a_item, const std::string& a_shape)
	{
		std::scoped_lock l(g_ovLock);
		if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
			if (auto sit = it->second.shapes.find(a_shape); sit != it->second.shapes.end()) {
				return { sit->second, Source::kSave };
			}
		}
		return SharedShapeLocked(a_item, a_shape);
	}

	Resolved ResolveArmor(const RE::TESForm* a_item)
	{
		std::scoped_lock l(g_ovLock);
		if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end() && it->second.mode) {
			return { *it->second.mode, Source::kSave };
		}
		return SharedArmorLocked(a_item);
	}

	// ---- shared file

	std::filesystem::path SharedPath()
	{
		return std::filesystem::absolute("Data/SKSE/Plugins/DynamicClippingFix_Overrides.json");
	}

	std::optional<Mode> ModeFromText(std::string a_text)
	{
		std::transform(a_text.begin(), a_text.end(), a_text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		for (std::uint8_t i = 0; i < 4; ++i) {
			std::string n = kModeNames[i];
			std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (a_text == n) {
				return static_cast<Mode>(i);
			}
		}
		if (a_text == "hide" || a_text == "cull") {
			return Mode::kHide;
		}
		if (a_text == "push") {
			return Mode::kPush;
		}
		return std::nullopt;
	}

	void LoadShared()
	{
		std::map<std::string, ArmorOverride> loaded;
		std::map<std::string, SharedActor>   refs, bases;
		bool                                 fixOn = true;
		const auto path = SharedPath();
		std::ifstream f(path, std::ios::binary);
		if (f) {
			std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			rapidjson::Document doc;
			doc.Parse(text.c_str());
			if (doc.HasParseError() || !doc.IsObject()) {
				logger::warn("{}: not valid JSON (offset {}) - shared settings not loaded", path.string(), doc.GetErrorOffset());
			} else {
			if (doc.HasMember("fixEnabled") && doc["fixEnabled"].IsBool()) {
				fixOn = doc["fixEnabled"].GetBool();
			}
			for (auto [section, out] : { std::pair{ "actors", &refs }, std::pair{ "actorBases", &bases } }) {
				if (!doc.HasMember(section) || !doc[section].IsObject()) {
					continue;
				}
				auto& sec = doc[section];
				for (auto it = sec.MemberBegin(); it != sec.MemberEnd(); ++it) {
					if (!it->value.IsObject() || !it->value.HasMember("fix") || !it->value["fix"].IsBool()) {
						continue;
					}
					SharedActor a;
					a.on = it->value["fix"].GetBool();
					if (it->value.HasMember("name") && it->value["name"].IsString()) {
						a.name = it->value["name"].GetString();
					}
					(*out)[it->name.GetString()] = std::move(a);
				}
			}
			if (doc.HasMember("armors") && doc["armors"].IsObject()) {
				auto& armors = doc["armors"];
				for (auto ait = armors.MemberBegin(); ait != armors.MemberEnd(); ++ait) {
					auto& a = *ait;
					if (!a.value.IsObject()) {
						continue;
					}
					ArmorOverride o;
					if (a.value.HasMember("name") && a.value["name"].IsString()) {
						o.name = a.value["name"].GetString();
					}
					if (a.value.HasMember("mode") && a.value["mode"].IsString()) {
						o.mode = ModeFromText(a.value["mode"].GetString());
					}
					if (a.value.HasMember("keepVisible") && a.value["keepVisible"].IsObject()) {
						auto& kvs = a.value["keepVisible"];
						for (auto kit = kvs.MemberBegin(); kit != kvs.MemberEnd(); ++kit) {
							auto readOne = [&](const rapidjson::Value& kv) {
								if (kv.IsObject() && kv.HasMember("vertexCount") && kv["vertexCount"].IsUint() && kv.HasMember("vertices") &&
									kv["vertices"].IsString()) {
									KeepMask km;
									km.id.count = kv["vertexCount"].GetUint();
									if (kv.HasMember("triangleCount") && kv["triangleCount"].IsUint()) {
										km.id.tris = kv["triangleCount"].GetUint();
									}
									if (kv.HasMember("signature") && kv["signature"].IsString()) {
										try {
											km.id.sig = std::stoull(kv["signature"].GetString(), nullptr, 16);
										} catch (...) {
										}
									}
									km.verts = TextToRanges(kv["vertices"].GetString());
									PutMask(o.keep[kit->name.GetString()], std::move(km));
								}
							};
							if (kit->value.IsArray()) {
								for (auto& kv : kit->value.GetArray()) {
									readOne(kv);
								}
							} else {
								readOne(kit->value);  // older file: one mask per name
							}
						}
					}
					if (a.value.HasMember("enabled") && a.value["enabled"].IsBool()) {
						o.enabled = a.value["enabled"].GetBool();
					}
					if (a.value.HasMember("shapesEnabled") && a.value["shapesEnabled"].IsObject()) {
						auto& se = a.value["shapesEnabled"];
						for (auto eit = se.MemberBegin(); eit != se.MemberEnd(); ++eit) {
							if (eit->value.IsBool()) {
								o.shapeEnabled[eit->name.GetString()] = eit->value.GetBool();
							}
						}
					}
					if (a.value.HasMember("boneWeights") && a.value["boneWeights"].IsBool()) {
						o.weights = a.value["boneWeights"].GetBool();
					}
					if (a.value.HasMember("shapesBoneWeights") && a.value["shapesBoneWeights"].IsObject()) {
						auto& sw = a.value["shapesBoneWeights"];
						for (auto wit = sw.MemberBegin(); wit != sw.MemberEnd(); ++wit) {
							if (wit->value.IsBool()) {
								o.shapeWeights[wit->name.GetString()] = wit->value.GetBool();
							}
						}
					}
					if (a.value.HasMember("shapes") && a.value["shapes"].IsObject()) {
						auto& shapes = a.value["shapes"];
						for (auto sit = shapes.MemberBegin(); sit != shapes.MemberEnd(); ++sit) {
							auto& sh = *sit;
							if (sh.value.IsString()) {
								if (auto m = ModeFromText(sh.value.GetString())) {
									o.shapes[sh.name.GetString()] = *m;
								}
							}
						}
					}
					loaded[a.name.GetString()] = std::move(o);
				}
			}
			}
		}
		logger::info("Shared armor settings: {} armor piece(s) from {}", loaded.size(), path.filename().string());
		std::scoped_lock l(g_ovLock);
		g_shared = std::move(loaded);
		g_sharedActorRefs = std::move(refs);
		g_sharedActorBases = std::move(bases);
		g_fixEnabled = fixOn;
		logger::info("Shared actor settings: {} actor(s), {} base NPC(s); fix {}", g_sharedActorRefs.size(), g_sharedActorBases.size(),
			fixOn ? "on" : "OFF (only pieces and shapes given their own settings are handled)");
	}

	// caller holds g_ovLock
	void WriteSharedLocked()
	{
		rapidjson::StringBuffer                          buf;
		rapidjson::PrettyWriter<rapidjson::StringBuffer> w(buf);
		w.SetIndent(' ', 2);
		w.StartObject();
		w.Key("version");
		w.Int(1);
		w.Key("fixEnabled");
		w.Bool(g_fixEnabled.load());
		for (auto [section, src] : { std::pair{ "actors", &g_sharedActorRefs }, std::pair{ "actorBases", &g_sharedActorBases } }) {
			if (src->empty()) {
				continue;
			}
			w.Key(section);
			w.StartObject();
			for (auto& [key, a] : *src) {
				w.Key(key.c_str());
				w.StartObject();
				if (!a.name.empty()) {
					w.Key("name");
					w.String(a.name.c_str());
				}
				w.Key("fix");
				w.Bool(a.on);
				w.EndObject();
			}
			w.EndObject();
		}
		w.Key("armors");
		w.StartObject();
		for (auto& [key, o] : g_shared) {
			if (EmptyOverride(o)) {
				continue;
			}
			w.Key(key.c_str());
			w.StartObject();
			if (!o.name.empty()) {
				w.Key("name");
				w.String(o.name.c_str());
			}
			if (o.mode) {
				w.Key("mode");
				w.String(kModeNames[static_cast<int>(*o.mode)]);
			}
			if (o.enabled) {
				w.Key("enabled");
				w.Bool(*o.enabled);
			}
			w.Key("shapes");
			w.StartObject();
			for (auto& [name, m] : o.shapes) {
				w.Key(name.c_str());
				w.String(kModeNames[static_cast<int>(m)]);
			}
			w.EndObject();
			if (!o.keep.empty()) {
				w.Key("keepVisible");
				w.StartObject();
				for (auto& [body, list] : o.keep) {
					w.Key(body.c_str());
					w.StartArray();
					for (auto& km : list) {
						w.StartObject();
						w.Key("vertexCount");
						w.Uint(km.id.count);
						if (km.id.tris) {
							w.Key("triangleCount");
							w.Uint(km.id.tris);
						}
						if (km.id.sig) {
							w.Key("signature");
							const auto sig = std::format("{:016X}", km.id.sig);
							w.String(sig.c_str());
						}
						w.Key("vertices");
						const auto text = RangesToText(km.verts);
						w.String(text.c_str());
						w.EndObject();
					}
					w.EndArray();
				}
				w.EndObject();
			}
			if (!o.shapeEnabled.empty()) {
				w.Key("shapesEnabled");
				w.StartObject();
				for (auto& [name, on] : o.shapeEnabled) {
					w.Key(name.c_str());
					w.Bool(on);
				}
				w.EndObject();
			}
			if (o.weights) {
				w.Key("boneWeights");
				w.Bool(*o.weights);
			}
			if (!o.shapeWeights.empty()) {
				w.Key("shapesBoneWeights");
				w.StartObject();
				for (auto& [name, on] : o.shapeWeights) {
					w.Key(name.c_str());
					w.Bool(on);
				}
				w.EndObject();
			}
			w.EndObject();
		}
		w.EndObject();
		w.EndObject();
		const auto      path = SharedPath();
		const auto      tmp = path.string() + ".tmp";
		{
			std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
			if (!f) {
				logger::warn("could not write {}", tmp);
				return;
			}
			f.write(buf.GetString(), static_cast<std::streamsize>(buf.GetSize()));
		}
		std::error_code ec;
		std::filesystem::rename(tmp, path, ec);
		if (ec) {
			std::filesystem::remove(path, ec);
			std::filesystem::rename(tmp, path, ec);
		}
	}

	// ---- edits (menu)

	// caller holds g_ovLock
	void PruneLocked(RE::FormID a_form, const RE::TESForm* a_item, const std::string& a_key)
	{
		// save layer: drop entries equal to what the shared layer gives anyway
		if (auto it = g_overrides.find(a_form); it != g_overrides.end()) {
			auto& o = it->second;
			for (auto sit = o.shapes.begin(); sit != o.shapes.end();) {
				sit = sit->second == SharedShapeLocked(a_item, sit->first).mode ? o.shapes.erase(sit) : std::next(sit);
			}
			if (o.mode && *o.mode == SharedArmorLocked(a_item).mode) {
				o.mode.reset();
			}
			for (auto sit = o.shapeEnabled.begin(); sit != o.shapeEnabled.end();) {
				sit = sit->second == SharedShapeOnLocked(a_item, sit->first).on ? o.shapeEnabled.erase(sit) : std::next(sit);
			}
			if (o.enabled && *o.enabled == SharedArmorOnLocked(a_item).on) {
				o.enabled.reset();
			}
			bool        viaT = false;
			const auto* sh = SharedFor(a_item, viaT);
			for (auto sit = o.shapeWeights.begin(); sit != o.shapeWeights.end();) {
				bool same = false;
				if (sh) {
					auto x = sh->shapeWeights.find(sit->first);
					same = x != sh->shapeWeights.end() && x->second == sit->second;
				}
				sit = same ? o.shapeWeights.erase(sit) : std::next(sit);
			}
			if (o.weights && sh && sh->weights && *sh->weights == *o.weights) {
				o.weights.reset();
			}
			if (EmptyOverride(o)) {
				g_overrides.erase(it);
			}
		}
		// shared layer: Auto is the default
		if (auto it = g_shared.find(a_key); it != g_shared.end()) {
			auto& o = it->second;
			for (auto sit = o.shapes.begin(); sit != o.shapes.end();) {
				sit = sit->second == Mode::kAuto ? o.shapes.erase(sit) : std::next(sit);
			}
			if (o.mode && *o.mode == Mode::kAuto) {
				o.mode.reset();
			}
			for (auto sit = o.shapeEnabled.begin(); sit != o.shapeEnabled.end();) {
				sit = sit->second ? o.shapeEnabled.erase(sit) : std::next(sit);
			}
			if (o.enabled && *o.enabled) {
				o.enabled.reset();
			}
			if (EmptyOverride(o)) {
				g_shared.erase(it);
			}
		}
	}

	ArmorOverride& TargetLocked(const RE::TESForm* a_item, bool a_shared)
	{
		if (a_shared) {
			auto& o = g_shared[FormKey(a_item)];
			o.name = a_item->GetName();
			return o;
		}
		return g_overrides[a_item->GetFormID()];
	}

	bool CanShare(const RE::TESForm* a_item) { return !FormKey(a_item).empty(); }

	void SetShapeMode(const RE::TESForm* a_item, const std::string& a_shape, Mode a_mode)
	{
		const bool shared = g_editShared && CanShare(a_item);
		std::scoped_lock l(g_ovLock);
		TargetLocked(a_item, shared).shapes[a_shape] = a_mode;
		if (shared) {
			// a shared edit is meant to show here too: drop this save's own entry for it
			if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
				it->second.shapes.erase(a_shape);
			}
		}
		PruneLocked(a_item->GetFormID(), a_item, FormKey(a_item));
		if (shared) {
			WriteSharedLocked();
		}
	}

	// Shapes that had the armor's previous mode follow it to the new one; the others keep theirs.
	void SetArmorMode(const RE::TESForm* a_item, Mode a_mode, const std::vector<std::string>& a_shapes)
	{
		const bool shared = g_editShared && CanShare(a_item);
		const auto old = ResolveArmor(a_item).mode;
		std::vector<std::string> follow;
		for (auto& n : a_shapes) {
			if (ResolveShape(a_item, n).mode == old) {
				follow.push_back(n);
			}
		}
		std::scoped_lock l(g_ovLock);
		auto& t = TargetLocked(a_item, shared);
		for (auto& n : follow) {
			t.shapes[n] = a_mode;
		}
		t.mode = a_mode;
		if (shared) {
			if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
				for (auto& n : follow) {
					it->second.shapes.erase(n);
				}
				it->second.mode.reset();
			}
		}
		PruneLocked(a_item->GetFormID(), a_item, FormKey(a_item));
		if (shared) {
			WriteSharedLocked();
		}
	}

	void SetShapeOn(const RE::TESForm* a_item, const std::string& a_shape, bool a_on)
	{
		const bool shared = g_editShared && CanShare(a_item);
		std::scoped_lock l(g_ovLock);
		TargetLocked(a_item, shared).shapeEnabled[a_shape] = a_on;
		if (shared) {
			if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
				it->second.shapeEnabled.erase(a_shape);
			}
		}
		PruneLocked(a_item->GetFormID(), a_item, FormKey(a_item));
		if (shared) {
			WriteSharedLocked();
		}
	}

	void SetArmorOn(const RE::TESForm* a_item, bool a_on)
	{
		const bool shared = g_editShared && CanShare(a_item);
		std::scoped_lock l(g_ovLock);
		TargetLocked(a_item, shared).enabled = a_on;
		if (shared) {
			if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
				it->second.enabled.reset();
			}
		}
		PruneLocked(a_item->GetFormID(), a_item, FormKey(a_item));
		if (shared) {
			WriteSharedLocked();
		}
	}

	void SetArmorWeights(const RE::TESForm* a_item, std::optional<bool> a_on)
	{
		const bool shared = g_editShared && CanShare(a_item);
		std::scoped_lock l(g_ovLock);
		TargetLocked(a_item, shared).weights = a_on;
		if (shared) {
			if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
				it->second.weights.reset();
			}
		}
		PruneLocked(a_item->GetFormID(), a_item, FormKey(a_item));
		if (shared) {
			WriteSharedLocked();
		}
	}

	void SetShapeWeights(const RE::TESForm* a_item, const std::string& a_shape, std::optional<bool> a_on)
	{
		const bool shared = g_editShared && CanShare(a_item);
		std::scoped_lock l(g_ovLock);
		auto&            t = TargetLocked(a_item, shared);
		if (a_on) {
			t.shapeWeights[a_shape] = *a_on;
		} else {
			t.shapeWeights.erase(a_shape);
		}
		if (shared) {
			if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
				it->second.shapeWeights.erase(a_shape);
			}
		}
		PruneLocked(a_item->GetFormID(), a_item, FormKey(a_item));
		if (shared) {
			WriteSharedLocked();
		}
	}

	void SetKeep(const RE::TESForm* a_item, const std::string& a_body, const BodyId& a_id, std::vector<std::uint32_t> a_keep)
	{
		const bool shared = g_editShared && CanShare(a_item);
		std::sort(a_keep.begin(), a_keep.end());
		a_keep.erase(std::unique(a_keep.begin(), a_keep.end()), a_keep.end());
		std::scoped_lock l(g_ovLock);
		auto& t = TargetLocked(a_item, shared);
		if (shared && a_keep.empty()) {
			EraseMask(t.keep, a_body, a_id);
		} else {
			// an empty mask in a save still overrides a shared one
			PutMask(t.keep[a_body], KeepMask{ a_id, std::move(a_keep) });
		}
		if (shared) {
			if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
				EraseMask(it->second.keep, a_body, a_id);
			}
		}
		PruneLocked(a_item->GetFormID(), a_item, FormKey(a_item));
		if (shared) {
			WriteSharedLocked();
		}
	}

	// This save's settings for the piece are dropped: it follows the shared file again.
	void ResetPieceToShared(const RE::TESForm* a_item)
	{
		std::scoped_lock l(g_ovLock);
		g_overrides.erase(a_item->GetFormID());
	}

	// The piece's current modes (whatever their source) become its shared settings.
	void SavePieceToShared(const RE::TESForm* a_item, const std::vector<std::string>& a_shapes)
	{
		if (!CanShare(a_item)) {
			return;
		}
		std::vector<std::tuple<std::string, Mode, bool, std::optional<bool>>> modes;
		for (auto& n : a_shapes) {
			modes.push_back({ n, ResolveShape(a_item, n).mode, ResolveShapeOn(a_item, n).on, ShapeWeights(a_item, n).on });
		}
		const auto armorMode = ResolveArmor(a_item).mode;
		const auto armorOn = ResolveArmorOn(a_item).on;
		const auto armorWeights = PieceWeights(a_item).on;
		std::map<std::string, std::vector<KeepMask>> saveKeep;
		{
			std::scoped_lock l(g_ovLock);
			if (auto it = g_overrides.find(a_item->GetFormID()); it != g_overrides.end()) {
				saveKeep = it->second.keep;
			}
		}
		std::scoped_lock l(g_ovLock);
		auto& o = TargetLocked(a_item, true);
		for (auto& [body, list] : saveKeep) {
			for (auto& km : list) {
				if (km.verts.empty()) {
					EraseMask(o.keep, body, km.id);
				} else {
					PutMask(o.keep[body], km);
				}
			}
		}
		for (auto& [n, m, on, wt] : modes) {
			o.shapes[n] = m;
			o.shapeEnabled[n] = on;
			if (wt) {
				o.shapeWeights[n] = *wt;
			} else {
				o.shapeWeights.erase(n);
			}
		}
		o.mode = armorMode;
		o.enabled = armorOn;
		o.weights = armorWeights;
		g_overrides.erase(a_item->GetFormID());
		PruneLocked(a_item->GetFormID(), a_item, FormKey(a_item));
		WriteSharedLocked();
	}
}
