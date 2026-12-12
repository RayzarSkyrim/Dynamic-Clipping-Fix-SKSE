#pragma once
// RaceMenu (SKEE) BodyMorph hooks: refresh after morph changes.

namespace DCF
{

	namespace Skee
	{

		// From SKEE's IPluginInterface.h (skee64, expired6978/SKSE64Plugins)
		struct IInterfaceMap
		{
			virtual void* QueryInterface(const char* a_name) = 0;
			virtual bool  AddInterface(const char* a_name, void* a_interface) = 0;
			virtual void* RemoveInterface(const char* a_name) = 0;
		};

		struct InterfaceExchangeMessage
		{
			static constexpr std::uint32_t kMessage_ExchangeInterface = 0x9E3779B9;
			IInterfaceMap*                 interfaceMap = nullptr;
		};

		// IBodyMorphInterface vtable: 0 destructor, 1 GetVersion, 2 Revert, 3 SetMorph, 4 GetMorph,
		// 5 ClearMorph, 6 GetBodyMorphs, 7 ClearBodyMorphNames, 8 VisitMorphs, 9 VisitKeys,
		// 10 VisitMorphValues, 11 ClearMorphs, 12 ApplyVertexDiff, 13 ApplyBodyMorphs, 14 UpdateModelWeight
		inline constexpr std::size_t kGetVersion = 1;
		inline constexpr std::size_t kApplyBodyMorphs = 13;
		inline constexpr std::size_t kUpdateModelWeight = 14;
		inline constexpr std::size_t kAddMorphShapeCallback = 25;  // interface version 5+

		using ShapeCallback = void (*)(RE::TESObjectREFR*, RE::NiAVObject*, RE::BSGeometry*, RE::NiSkinPartition*, void*);
		using AddShapeCallbackFn = void (*)(void* a_self, ShapeCallback a_cb, std::uint64_t a_order);

		using UpdateFn = void (*)(void* a_self, RE::TESObjectREFR* a_refr, bool a_flag);
		extern void*                 g_iface;
		inline constexpr std::size_t kVisitMorphValues = 10;

		// IBodyMorphInterface::MorphValueVisitor
		struct MorphValueVisitor
		{
			virtual void Visit(RE::TESObjectREFR* a_refr, const char* a_name, const char* a_key, float a_value) = 0;
		};

		struct HashVisitor : MorphValueVisitor
		{
			std::uint64_t sum = 0;
			std::uint64_t count = 0;
			void          Visit(RE::TESObjectREFR*, const char* a_name, const char* a_key, float a_value) override
			{
				std::uint64_t h = 1469598103934665603ull;
				for (auto* p : { a_name, a_key }) {
					for (; p && *p; ++p) {
						h = (h ^ static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(*p)))) * 1099511628211ull;
					}
					h = (h ^ 0xFF) * 1099511628211ull;
				}
				h ^= static_cast<std::uint64_t>(std::llround(static_cast<double>(a_value) * 1000.0)) * 0x9E3779B97F4A7C15ull;
				sum += h * 0xBF58476D1CE4E5B9ull;  // order-independent
				++count;
			}
		};
		extern UpdateFn         g_applyBodyMorphs;
		extern UpdateFn         g_updateModelWeight;
		extern std::atomic<int> g_seen;

		void OnMorphUpdate(RE::TESObjectREFR* a_refr);

		void QueueImmediateCheck(RE::TESObjectREFR* a_refr);

		void HookApplyBodyMorphs(void* a_self, RE::TESObjectREFR* a_refr, bool a_defer);

		void HookUpdateModelWeight(void* a_self, RE::TESObjectREFR* a_refr, bool a_immediate);

		void Install();
	}
}
