// Glow highlight for pieces and shapes (Equipped armor page).
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	namespace Highlight
	{

		RE::TESEffectShader* g_shader = nullptr;
		std::string          g_from;

		std::mutex                                           lock;
		std::string                                          activeId;  // which row/piece glows (menu)

		RE::TESEffectShader* FindSource(const std::string& a_spec)
		{
			if (a_spec.empty()) {
				return nullptr;
			}
			if (auto bar = a_spec.find('|'); bar != std::string::npos) {
				try {
					const auto local = static_cast<RE::FormID>(std::stoul(a_spec.substr(bar + 1), nullptr, 16));
					if (auto* dh = RE::TESDataHandler::GetSingleton()) {
						return dh->LookupForm<RE::TESEffectShader>(local, a_spec.substr(0, bar));
					}
				} catch (...) {
				}
				return nullptr;
			}
			return RE::TESForm::LookupByEditorID<RE::TESEffectShader>(a_spec);
		}

		void Init()
		{
			const auto cfg = CopySettings();
			auto*      factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESEffectShader>();
			auto*      sh = factory ? factory->Create() : nullptr;
			if (!sh) {
				logger::warn("Glow: could not create an effect shader");
				return;
			}
			RE::TESEffectShader* src = FindSource(cfg.highlightSource);
			if (!src) {
				for (auto id : { "GhostFXShader", "DetectLifeFXS", "LifeDetectedFXS", "AbsorbBlueFXS" }) {
					if ((src = FindSource(id)) != nullptr) {
						break;
					}
				}
			}
			auto& d = sh->data;
			if (src) {
				d = src->data;
				sh->fillTexture.textureName = src->fillTexture.textureName;
				sh->membranePaletteTexture.textureName = src->membranePaletteTexture.textureName;
				g_from = std::format("copy of {} [{:08X}]", src->GetFormEditorID(), src->GetFormID());
			} else {
				// built from scratch: additive edge glow only
				d.membraneShaderSourceBlendMode = static_cast<RE::D3DBLEND>(5);  // SRCALPHA
				d.membraneShaderDestBlendMode = static_cast<RE::D3DBLEND>(2);    // ONE
				d.membraneShaderBlendOperation = static_cast<RE::D3DBLENDOP>(1);  // ADD
				d.membraneShaderZTestFunction = RE::D3DCMPFUNC::kLessEqual;
				d.edgeEffectFallOff = 1.0f;
				d.fillTextureEffectFullAlphaRatio = 0.0f;
				d.fillTextureEffectPersistentAlphaRatio = 0.0f;
				d.colorScale = 1.0f;
				g_from = "built from scratch (no vanilla shader found)";
			}
			RE::Color c(0x00E5FFu);
			try {
				c = RE::Color(static_cast<std::uint32_t>(std::stoul(cfg.highlightColor, nullptr, 16)));
			} catch (...) {
			}
			c.alpha = 255;
			d.edgeEffectColor = c;
			d.fillTextureEffectColorKey1 = c;
			d.fillTextureEffectColorKey2 = c;
			d.fillTextureEffectColorKey3 = c;
			d.edgeEffectAlphaFadeInTime = 0.15f;
			d.edgeEffectFullAlphaTime = 100000.0f;
			d.edgeEffectAlphaFadeOutTime = 0.2f;
			d.edgeEffectPersistentAlphaRatio = 1.0f;
			d.edgeEffectFullAlphaRatio = 1.0f;
			d.edgeEffectAlphaPulseAmplitude = 0.35f;
			d.edgeEffectAlphaPulseFrequency = 1.5f;
			d.fillTextureEffectAlphaFadeInTime = 0.15f;
			d.fillTextureEffectFullAlphaTime = 100000.0f;
			d.fillTextureEffectAlphaFadeOutTime = 0.2f;
			// nothing that changes or dissolves the shape, no particles, sounds or extra models
			d.holesStartTime = d.holesEndTime = 0.0f;
			d.holesStartVal = d.holesEndVal = 0.0f;
			sh->holesTexture.textureName = "";
			d.addonModels = nullptr;
			d.ambientSound = nullptr;
			d.particleShaderPersistantParticleCount = 0.0f;
			d.particleShaderFullParticleBirthRatio = 0.0f;
			d.flags.set(RE::EffectShaderData::Flags::kDisableParticleShader);
			d.flags.reset(RE::EffectShaderData::Flags::kSkinOnly, RE::EffectShaderData::Flags::kUseBloodGeometry,
				RE::EffectShaderData::Flags::kIgnoreWeapons);
			g_shader = sh;
			logger::info("Glow shader ready: {}, colour {:06X}, form ID {:08X}", g_from, (c.red << 16) | (c.green << 8) | c.blue, sh->GetFormID());
		}

		// Checked glow boxes: "actor|armor|shape" or "actor|armor|*" for a whole piece. Never saved;
		// cleared on every save load and new game.
		std::set<std::string> g_on;  // guarded by lock
		std::atomic<bool>     g_any{ false };

		std::string Id(RE::FormID a_actor, RE::FormID a_armor, const std::string& a_shape)
		{
			return std::format("{:08X}|{:08X}|{}", a_actor, a_armor, a_shape);
		}

		bool IsOn(const std::string& a_id)
		{
			std::scoped_lock l(lock);
			return g_on.contains(a_id);
		}

		std::size_t CountOn()
		{
			std::scoped_lock l(lock);
			return g_on.size();
		}

		// main thread
		void StopAll()
		{
			const auto n = RemoveOurs([](RE::ShaderReferenceEffect*) { return true; });
			if (n) {
				logger::info("Glow: {} glow(s) removed", n);
			}
		}

		// main thread: forget every box and stop every glow (save loaded, new game, before saving)
		void Clear()
		{
			{
				std::scoped_lock l(lock);
				g_on.clear();
			}
			g_any = false;
			StopAll();
		}

		// main thread: make the running glows match the boxes for the shapes currently worn.
		// a_shapes: (armor form, shape key, geometry) for everything listed for the actor.
		void Sync(RE::FormID a_actor, const std::vector<std::tuple<RE::FormID, std::string, RE::BSGeometry*>>& a_shapes)
		{
			auto actor = RE::TESForm::LookupByID<RE::Actor>(a_actor);
			if (!g_shader || !actor || !actor->Is3DLoaded()) {
				return;
			}
			std::set<RE::NiAVObject*> want;
			{
				std::scoped_lock l(lock);
				for (auto& [form, key, geom] : a_shapes) {
					if (g_on.contains(Id(a_actor, form, key)) || g_on.contains(Id(a_actor, form, "*"))) {
						want.insert(geom);
					}
				}
			}
			std::set<RE::NiAVObject*> running;
			const auto                handle = actor->GetHandle();
			// unchecked, or no longer worn
			RemoveOurs([&](RE::ShaderReferenceEffect* a_fx) { return a_fx->target == handle && !want.contains(a_fx->targetRoot.get()); });
			ForOurs([&](RE::ShaderReferenceEffect* a_fx) {
				if (a_fx->target == handle) {
					running.insert(a_fx->targetRoot.get());
				}
			});
			std::uint32_t started = 0;
			for (auto* g : want) {
				if (!running.contains(g) && g->parent) {
					actor->ApplyEffectShader(g_shader, -1.0f, nullptr, false, false, g);
					++started;
				}
			}
			std::uint32_t total = 0;
			ForOurs([&](RE::ShaderReferenceEffect*) { ++total; });
			g_any = total > 0 || !want.empty();
			static int logged = 0;
			if (started && logged++ < 5) {
				logger::info("Glow: started on {} shape(s); {} glow(s) running", started, total);
			}
		}

		// While the game is paused (the mod menu is open) the game does not advance temporary effects,
		// so a new glow would stay invisible. Our glows are advanced here instead. Main thread.
		void TickPaused(float a_dt)
		{
			auto* ui = RE::UI::GetSingleton();
			if (!g_any || !ui || !ui->GameIsPaused()) {
				return;
			}
			std::uint32_t updated = 0, waiting = 0;
			ForOurs([&](RE::ShaderReferenceEffect* a_fx) {
				if (!a_fx->initialized) {
					++waiting;  // the game sets it up on its next unpaused update
					return;
				}
				a_fx->Update(a_dt);
				++updated;
			});
			static int logged = 0;
			if ((updated || waiting) && logged++ < 3) {
				logger::info("Glow while paused: {} advanced, {} not set up yet", updated, waiting);
			}
		}

		void Set(RE::FormID a_actor, const std::string& a_id, bool a_on)
		{
			{
				std::scoped_lock l(lock);
				if (a_on) {
					g_on.insert(a_id);
				} else {
					g_on.erase(a_id);
				}
			}
			g_any = true;
			Listing::stale = true;  // the listing rebuild calls Sync
			SKSE::GetTaskInterface()->AddTask([a_actor]() { Listing::Build(a_actor); });
		}
	}
}
