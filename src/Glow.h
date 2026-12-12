#pragma once
// Glow highlight for pieces and shapes (Equipped armor page).

namespace DCF
{

	namespace Highlight
	{

		extern RE::TESEffectShader* g_shader;
		extern std::string          g_from;

		extern std::mutex                                           lock;
		extern std::string                                          activeId;

		RE::TESEffectShader* FindSource(const std::string& a_spec);

		void Init();

		// Our glows, found among the game's running shader effects. (ApplyEffectShader's return value is
		// not a usable effect pointer on this game version, so it is not kept.)
		template <class F>
		void ForOurs(F&& a_fn)
		{
			if (!g_shader) {
				return;
			}
			if (auto* pl = RE::ProcessLists::GetSingleton()) {
				pl->ForEachShaderEffect([&](RE::ShaderReferenceEffect* a_fx) {
					if (a_fx && a_fx->effectData == g_shader && !a_fx->finished) {
						a_fn(a_fx);
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
		}

		// Checked glow boxes: "actor|armor|shape" or "actor|armor|*" for a whole piece. Never saved;
		// cleared on every save load and new game.
		extern std::set<std::string> g_on;
		extern std::atomic<bool>     g_any;

		std::string Id(RE::FormID a_actor, RE::FormID a_armor, const std::string& a_shape);

		bool IsOn(const std::string& a_id);

		std::size_t CountOn();

		// Main thread. Takes our glows out of the game's effect list and detaches them from their shapes
		// right away - only marking them finished leaves the glow on the shape, and the game would
		// still write them into a save.
		template <class P>
		std::uint32_t RemoveOurs(P&& a_pred)
		{
			auto* pl = RE::ProcessLists::GetSingleton();
			if (!pl || !g_shader) {
				return 0;
			}
			std::vector<RE::NiPointer<RE::BSTempEffect>> removed;
			{
				RE::BSSpinLockGuard guard(pl->magicEffectsLock);
				auto&               arr = pl->magicEffects;
				for (std::uint32_t i = 0; i < arr.size();) {
					auto* fx = arr[i] ? skyrim_cast<RE::ShaderReferenceEffect*>(arr[i].get()) : nullptr;
					if (fx && fx->effectData == g_shader && a_pred(fx)) {
						removed.push_back(arr[i]);
						arr.erase(arr.begin() + i);
					} else {
						++i;
					}
				}
			}
			for (auto& e : removed) {
				auto* fx = static_cast<RE::ShaderReferenceEffect*>(e.get());
				fx->Detach();
				fx->finished = true;
			}
			return static_cast<std::uint32_t>(removed.size());
		}

		// main thread
		void StopAll();

		// main thread: forget every box and stop every glow (save loaded, new game, before saving)
		void Clear();

		// main thread: make the running glows match the boxes for the shapes currently worn.
		// a_shapes: (armor form, shape key, geometry) for everything listed for the actor.
		void Sync(RE::FormID a_actor, const std::vector<std::tuple<RE::FormID, std::string, RE::BSGeometry*>>& a_shapes);

		// While the game is paused (the mod menu is open) the game does not advance temporary effects,
		// so a new glow would stay invisible. Our glows are advanced here instead. Main thread.
		void TickPaused(float a_dt);

		void Set(RE::FormID a_actor, const std::string& a_id, bool a_on);
	}
}
