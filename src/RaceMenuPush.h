#pragma once
// RaceMenu shape callback: the push added inside RaceMenu's own rebuilds.

namespace DCF
{

	// ---------------------------------------------------------------- RaceMenu shape callback
	// RaceMenu (interface v5) can call plugins while it rebuilds a morphed shape: after the morphs
	// are added, before the data is copied to the other partitions and uploaded. Adding the push
	// there makes it part of RaceMenu's own result, like a morph slider. Runs on RaceMenu's threads.

	struct PublishedPush
	{
		RE::NiPointer<RE::BSGeometry> geom;  // keeps the key alive
		std::vector<Vec>              push;  // per vertex, as in Modified::localPush
		std::vector<PushSample>       samples;
		bool                          fullPrec = false;
		std::shared_ptr<const WeightPatch> weights;  // bone weights written into the shape, if any
	};

	extern std::mutex                                                              g_pubLock;
	extern std::unordered_map<RE::BSGeometry*, std::shared_ptr<const PublishedPush>> g_published;

	extern std::atomic<int>  g_cbCalls;
	extern std::atomic<int>  g_cbOldPart;
	extern std::atomic<int>  g_cbAdded;
	extern std::atomic<bool> g_cbWorks;

	void Publish(RE::BSGeometry* a_geom, const std::vector<Vec>& a_push, const std::vector<PushSample>& a_samples, bool a_fullPrec,
		std::shared_ptr<const WeightPatch> a_weights = nullptr);

	void Unpublish(RE::BSGeometry* a_geom);

	// True when most sampled vertices already sit at their pushed position.
	bool SamplesKept(const Layout& a_L, const std::vector<PushSample>& a_samples);

	void OnRaceMenuShape(RE::TESObjectREFR* a_refr, RE::NiAVObject*, RE::BSGeometry* a_geom, RE::NiSkinPartition* a_part, void*);
}
