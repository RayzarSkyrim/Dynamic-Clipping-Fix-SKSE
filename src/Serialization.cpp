// SKSE co-save: selected actors and this save's armor settings.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	// ---------------------------------------------------------------- cosave

	void OnSave(SKSE::SerializationInterface* a_intfc)
	{
		std::map<RE::FormID, bool> actors;
		{
			std::scoped_lock l(g_selLock);
			actors = g_actorFix;
		}
		if (!a_intfc->OpenRecord(kRecordActors, kActorsVersion)) {
			return;
		}
		a_intfc->WriteRecordData(static_cast<std::uint32_t>(actors.size()));
		for (auto& [id, on] : actors) {
			a_intfc->WriteRecordData(id);
			a_intfc->WriteRecordData(static_cast<std::uint8_t>(on ? 1 : 0));
		}

		std::map<RE::FormID, ArmorOverride> ov;
		{
			std::scoped_lock l(g_ovLock);
			ov = g_overrides;
		}
		if (!a_intfc->OpenRecord(kRecordOverrides, kOverridesVersion)) {
			return;
		}
		a_intfc->WriteRecordData(static_cast<std::uint32_t>(ov.size()));
		for (auto& [form, o] : ov) {
			a_intfc->WriteRecordData(form);
			a_intfc->WriteRecordData(static_cast<std::uint8_t>(o.mode ? static_cast<std::uint8_t>(*o.mode) : 0xFF));  // 0xFF: inherit
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(o.shapes.size()));
			for (auto& [name, mode] : o.shapes) {
				const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(name.size(), 0xFFFF));
				a_intfc->WriteRecordData(len);
				a_intfc->WriteRecordData(name.data(), len);
				a_intfc->WriteRecordData(static_cast<std::uint8_t>(mode));
			}
			// version 3: on/off
			a_intfc->WriteRecordData(static_cast<std::uint8_t>(o.enabled ? (*o.enabled ? 1 : 0) : 0xFF));
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(o.shapeEnabled.size()));
			for (auto& [name, on] : o.shapeEnabled) {
				const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(name.size(), 0xFFFF));
				a_intfc->WriteRecordData(len);
				a_intfc->WriteRecordData(name.data(), len);
				a_intfc->WriteRecordData(static_cast<std::uint8_t>(on ? 1 : 0));
			}
			// version 6: keep-visible masks per body shape name, one per body build
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(o.keep.size()));
			for (auto& [body, list] : o.keep) {
				const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(body.size(), 0xFFFF));
				a_intfc->WriteRecordData(len);
				a_intfc->WriteRecordData(body.data(), len);
				a_intfc->WriteRecordData(static_cast<std::uint32_t>(list.size()));
				for (auto& km : list) {
					a_intfc->WriteRecordData(km.id.count);
					a_intfc->WriteRecordData(km.id.tris);
					a_intfc->WriteRecordData(km.id.sig);
					a_intfc->WriteRecordData(static_cast<std::uint32_t>(km.verts.size()));
					for (auto v : km.verts) {
						a_intfc->WriteRecordData(v);
					}
				}
			}
			// version 7: bone weight matching per piece and per shape
			a_intfc->WriteRecordData(static_cast<std::uint8_t>(o.weights ? (*o.weights ? 1 : 0) : 0xFF));
			a_intfc->WriteRecordData(static_cast<std::uint32_t>(o.shapeWeights.size()));
			for (auto& [name, on] : o.shapeWeights) {
				const auto len = static_cast<std::uint16_t>(std::min<std::size_t>(name.size(), 0xFFFF));
				a_intfc->WriteRecordData(len);
				a_intfc->WriteRecordData(name.data(), len);
				a_intfc->WriteRecordData(static_cast<std::uint8_t>(on ? 1 : 0));
			}
		}
	}

	Mode ReadMode(std::uint8_t a_v) { return a_v <= 3 ? static_cast<Mode>(a_v) : Mode::kAuto; }

	void ReadOverrides(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version, std::map<RE::FormID, ArmorOverride>& a_out)
	{
		std::uint32_t armors = 0;
		a_intfc->ReadRecordData(armors);
		for (std::uint32_t a = 0; a < armors; ++a) {
			RE::FormID    form = 0, fixed = 0;
			std::uint8_t  mode = 0;
			std::uint32_t shapes = 0;
			a_intfc->ReadRecordData(form);
			a_intfc->ReadRecordData(mode);
			a_intfc->ReadRecordData(shapes);
			ArmorOverride o;
			if (mode != 0xFF && !(a_version == 1 && mode == 0)) {  // version 1 stored Auto for "nothing set"
				o.mode = ReadMode(mode);
			}
			for (std::uint32_t k = 0; k < shapes; ++k) {
				std::uint16_t len = 0;
				a_intfc->ReadRecordData(len);
				std::string name(len, '\0');
				if (len) {
					a_intfc->ReadRecordData(name.data(), len);
				}
				std::uint8_t sm = 0;
				a_intfc->ReadRecordData(sm);
				o.shapes[NormalizeShapeName(name)] = ReadMode(sm);  // version 1 names were stored as seen
			}
			if (a_version >= 3) {
				std::uint8_t  en = 0xFF;
				std::uint32_t cnt = 0;
				a_intfc->ReadRecordData(en);
				if (en != 0xFF) {
					o.enabled = en != 0;
				}
				a_intfc->ReadRecordData(cnt);
				for (std::uint32_t k = 0; k < cnt; ++k) {
					std::uint16_t len = 0;
					a_intfc->ReadRecordData(len);
					std::string name(len, '\0');
					if (len) {
						a_intfc->ReadRecordData(name.data(), len);
					}
					std::uint8_t on = 1;
					a_intfc->ReadRecordData(on);
					o.shapeEnabled[name] = on != 0;
				}
			}
			if (a_version == 4) {  // one unnamed mask (test build): treated as the BaseShape mask
				std::uint8_t has = 0;
				a_intfc->ReadRecordData(has);
				if (has) {
					std::uint32_t cnt = 0, n = 0;
					a_intfc->ReadRecordData(cnt);
					a_intfc->ReadRecordData(n);
					KeepMask km;
					km.id.count = cnt;
					km.verts.resize(n);
					for (auto& v : km.verts) {
						a_intfc->ReadRecordData(v);
					}
					o.keep["BaseShape"].push_back(std::move(km));
				}
			} else if (a_version == 5) {  // one mask per name, vertex count only
				std::uint32_t nb = 0;
				a_intfc->ReadRecordData(nb);
				for (std::uint32_t b = 0; b < nb; ++b) {
					std::uint16_t len = 0;
					a_intfc->ReadRecordData(len);
					std::string body(len, '\0');
					if (len) {
						a_intfc->ReadRecordData(body.data(), len);
					}
					std::uint32_t cnt = 0, n = 0;
					a_intfc->ReadRecordData(cnt);
					a_intfc->ReadRecordData(n);
					KeepMask km;
					km.id.count = cnt;
					km.verts.resize(n);
					for (auto& v : km.verts) {
						a_intfc->ReadRecordData(v);
					}
					o.keep[body].push_back(std::move(km));
				}
			} else if (a_version >= 6) {
				std::uint32_t nb = 0;
				a_intfc->ReadRecordData(nb);
				for (std::uint32_t b = 0; b < nb; ++b) {
					std::uint16_t len = 0;
					a_intfc->ReadRecordData(len);
					std::string body(len, '\0');
					if (len) {
						a_intfc->ReadRecordData(body.data(), len);
					}
					std::uint32_t nm = 0;
					a_intfc->ReadRecordData(nm);
					auto& list = o.keep[body];
					for (std::uint32_t k = 0; k < nm; ++k) {
						KeepMask      km;
						std::uint32_t n = 0;
						a_intfc->ReadRecordData(km.id.count);
						a_intfc->ReadRecordData(km.id.tris);
						a_intfc->ReadRecordData(km.id.sig);
						a_intfc->ReadRecordData(n);
						km.verts.resize(n);
						for (auto& v : km.verts) {
							a_intfc->ReadRecordData(v);
						}
						list.push_back(std::move(km));
					}
				}
			}
			if (a_version >= 7) {
				std::uint8_t  wt = 0xFF;
				std::uint32_t cnt = 0;
				a_intfc->ReadRecordData(wt);
				if (wt != 0xFF) {
					o.weights = wt != 0;
				}
				a_intfc->ReadRecordData(cnt);
				for (std::uint32_t k = 0; k < cnt; ++k) {
					std::uint16_t len = 0;
					a_intfc->ReadRecordData(len);
					std::string name(len, '\0');
					if (len) {
						a_intfc->ReadRecordData(name.data(), len);
					}
					std::uint8_t on = 0;
					a_intfc->ReadRecordData(on);
					o.shapeWeights[name] = on != 0;
				}
			}
			if (a_intfc->ResolveFormID(form, fixed)) {
				a_out[fixed] = std::move(o);  // armors from removed plugins are dropped
			}
		}
	}

	void OnLoad(SKSE::SerializationInterface* a_intfc)
	{
		std::uint32_t type, version, length;
		std::map<RE::FormID, bool> actors;
		std::map<RE::FormID, ArmorOverride> ov;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type == kRecordOverrides && version >= 1 && version <= kOverridesVersion) {
				ReadOverrides(a_intfc, version, ov);
				continue;
			}
			if (type == kRecordActors && version == kActorsVersion) {
				std::uint32_t n = 0;
				a_intfc->ReadRecordData(n);
				for (std::uint32_t i = 0; i < n; ++i) {
					RE::FormID   id = 0, fixed = 0;
					std::uint8_t on = 1;
					a_intfc->ReadRecordData(id);
					a_intfc->ReadRecordData(on);
					if (a_intfc->ResolveFormID(id, fixed)) {
						actors[fixed] = on != 0;
					}
				}
				continue;
			}
			if (type != kRecordSelected || version != kRecordVersion) {
				continue;
			}
			// saves made before 1.1: the selected actors are set to On
			std::uint32_t n = 0;
			a_intfc->ReadRecordData(n);
			for (std::uint32_t i = 0; i < n; ++i) {
				RE::FormID id = 0, fixed = 0;
				a_intfc->ReadRecordData(id);
				if (a_intfc->ResolveFormID(id, fixed)) {
					actors.emplace(fixed, true);
				}
			}
		}
		logger::info("Save loaded: {} actor setting(s), this save's own settings for {} armor piece(s)", actors.size(), ov.size());
		{
			std::scoped_lock l(g_ovLock);
			g_overrides = std::move(ov);
		}
		std::scoped_lock l(g_selLock);
		g_actorFix = std::move(actors);
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		{
			std::scoped_lock l(g_ovLock);
			g_overrides.clear();
		}
		std::scoped_lock l(g_selLock);
		g_actorFix.clear();
		g_status.clear();
	}
}
