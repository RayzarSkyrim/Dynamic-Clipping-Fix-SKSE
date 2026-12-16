// RaceMenu (SKEE) integration: shape callback for pushes and BodyMorph update hooks.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	std::mutex                                                              g_pubLock;
	std::unordered_map<RE::BSGeometry*, std::shared_ptr<const PublishedPush>> g_published;

	std::atomic<int>  g_cbCalls{ 0 };       // calls seen (for the first log lines)
	std::atomic<int>  g_cbOldPart{ 0 };     // calls that passed the attached partition (unusable)
	std::atomic<int>  g_cbAdded{ 0 };       // pushes added, since the last summary
	std::atomic<bool> g_cbWorks{ false };   // at least one push was added inside a rebuild

	void Publish(RE::BSGeometry* a_geom, const std::vector<Vec>& a_push, const std::vector<PushSample>& a_samples, bool a_fullPrec,
		std::shared_ptr<const WeightPatch> a_weights)
	{
		auto d = std::make_shared<PublishedPush>();
		d->geom.reset(a_geom);
		d->push = a_push;
		d->samples = a_samples;
		d->fullPrec = a_fullPrec;
		d->weights = std::move(a_weights);
		std::scoped_lock l(g_pubLock);
		g_published[a_geom] = std::move(d);
	}

	void Unpublish(RE::BSGeometry* a_geom)
	{
		std::shared_ptr<const PublishedPush> keep;  // released outside the lock
		std::scoped_lock l(g_pubLock);
		if (auto it = g_published.find(a_geom); it != g_published.end()) {
			keep = std::move(it->second);
			g_published.erase(it);
		}
	}

	// True when most sampled vertices already sit at their pushed position.
	bool SamplesKept(const Layout& a_L, const std::vector<PushSample>& a_samples)
	{
		int kept = 0, total = 0;
		for (auto& smp : a_samples) {
			if (smp.block >= a_L.blocks.size() || smp.local >= a_L.blocks[smp.block].count) {
				return false;
			}
			const Vec c = ReadPos(a_L, a_L.blocks[smp.block], smp.local);
			++total;
			if ((c - smp.after).Len() < (c - smp.before).Len()) {
				++kept;
			}
		}
		return total > 0 && kept * 2 > total;
	}

	void OnRaceMenuShape(RE::TESObjectREFR* a_refr, RE::NiAVObject*, RE::BSGeometry* a_geom, RE::NiSkinPartition* a_part, void*)
	{
		const int n = g_cbCalls.fetch_add(1);
		if (!a_geom || !a_part) {
			return;
		}
		std::shared_ptr<const PublishedPush> d;
		{
			std::scoped_lock l(g_pubLock);
			if (auto it = g_published.find(a_geom); it != g_published.end()) {
				d = it->second;
			}
		}
		auto* skin = a_geom->GetGeometryRuntimeData().skinInstance.get();
		const bool attached = skin && skin->skinPartition.get() == a_part;
		if (n < 3) {
			logger::info("RaceMenu shape callback: '{}' of {:08X}, {} partition", a_geom->name.c_str(), a_refr ? a_refr->GetFormID() : 0,
				attached ? "ATTACHED (old)" : "new");
		}
		if (attached) {
			g_cbOldPart.fetch_add(1);
			return;  // changing the attached shape would not reach RaceMenu's result
		}
		if (!d) {
			return;
		}
		try {
			Layout      L;
			std::string why;
			if (!BuildLayout(a_part, L, why) || L.blocks.empty() || L.blocks[0].localIndices) {
				return;
			}
			const bool hasPush = !d->push.empty();
			const bool hasWeights = d->weights && !d->weights->Empty();
			if ((hasPush && L.total != d->push.size()) || (hasWeights && d->weights->verts.back() >= L.total)) {
				return;  // a different mesh now
			}
			L.fullPrec = d->fullPrec;
			// RaceMenu copies partition 0 to the others afterwards; write the others too in case it
			// does not (no GPU upload here: RaceMenu uploads the result itself)
			if (hasWeights && L.hasSkin) {
				ApplyPatchBytes(L, *d->weights, true);  // writing the same bytes again changes nothing
			}
			if (!hasPush || SamplesKept(L, d->samples)) {
				return;  // no push, or it already contains it (e.g. rebuilt without a reset)
			}
			for (auto& blk : L.blocks) {
				for (std::uint32_t l = 0; l < blk.count; ++l) {
					const Vec& v = d->push[blk.offset + l];
					if (v.Dot(v) > 0.0f) {
						WritePos(L, blk, l, ReadPos(L, blk, l) + v);
					}
				}
			}
			g_cbAdded.fetch_add(1);
			g_cbWorks = true;
		} catch (...) {
		}
	}

	namespace Skee
	{
		void*                 g_iface = nullptr;
		UpdateFn         g_applyBodyMorphs = nullptr;
		UpdateFn         g_updateModelWeight = nullptr;
		std::atomic<int> g_seen{ 0 };

		void OnMorphUpdate(RE::TESObjectREFR* a_refr)
		{
			if (!a_refr) {
				return;
			}
			const auto id = a_refr->GetFormID();
			if (!IsTracked(id) || !CopySettings().watchRebuilds) {
				return;
			}
			if (g_seen.fetch_add(1) < 3) {
				logger::info("RaceMenu morph update for {:08X} - shapes checked right after", id);
			}
			ScheduleRefresh(id);
			std::scoped_lock l(g_schedLock);
			g_morphReset.insert(id);
			const auto now = std::chrono::steady_clock::now();
			for (auto ms : { 500, 2000 }) {  // safety net in case the update lands later
				g_verify.insert({ now + std::chrono::milliseconds(ms), id });
			}
		}

		void QueueImmediateCheck(RE::TESObjectREFR* a_refr)
		{
			if (!a_refr || !IsTracked(a_refr->GetFormID()) || !CopySettings().watchRebuilds) {
				return;
			}
			// RaceMenu queues its shape swaps as tasks before returning; this task runs right after
			// them in the same frame, so the rebuilt shape gets the push back before it is drawn.
			const auto id = a_refr->GetFormID();
			SKSE::GetTaskInterface()->AddTask([id]() { Verify(id); });
		}

		void HookApplyBodyMorphs(void* a_self, RE::TESObjectREFR* a_refr, bool a_defer)
		{
			g_applyBodyMorphs(a_self, a_refr, a_defer);
			OnMorphUpdate(a_refr);
			QueueImmediateCheck(a_refr);
		}

		void HookUpdateModelWeight(void* a_self, RE::TESObjectREFR* a_refr, bool a_immediate)
		{
			g_updateModelWeight(a_self, a_refr, a_immediate);
			OnMorphUpdate(a_refr);
			QueueImmediateCheck(a_refr);
		}

		void Install()
		{
			InterfaceExchangeMessage msg;
			auto                     messaging = SKSE::GetMessagingInterface();
			if (!messaging || !messaging->Dispatch(InterfaceExchangeMessage::kMessage_ExchangeInterface, &msg, sizeof(msg), "skee") ||
				!msg.interfaceMap) {
				logger::info("RaceMenu (skee) not found - morph updates are not watched");
				return;
			}
			auto* morph = msg.interfaceMap->QueryInterface("BodyMorph");
			if (!morph) {
				logger::warn("RaceMenu has no BodyMorph interface - morph updates are not watched");
				return;
			}
			g_iface = morph;
			auto** vtable = *reinterpret_cast<void***>(morph);
			const auto version = reinterpret_cast<std::uint32_t (*)(void*)>(vtable[kGetVersion])(morph);
			if (version < 1 || version > 50) {
				logger::warn("RaceMenu BodyMorph interface version {} not recognised - morph updates are not watched", version);
				return;
			}
			DWORD old = 0;
			if (!VirtualProtect(&vtable[kApplyBodyMorphs], sizeof(void*) * 2, PAGE_READWRITE, &old)) {
				logger::warn("could not hook RaceMenu morph updates");
				return;
			}
			g_applyBodyMorphs = reinterpret_cast<UpdateFn>(vtable[kApplyBodyMorphs]);
			g_updateModelWeight = reinterpret_cast<UpdateFn>(vtable[kUpdateModelWeight]);
			vtable[kApplyBodyMorphs] = reinterpret_cast<void*>(&HookApplyBodyMorphs);
			vtable[kUpdateModelWeight] = reinterpret_cast<void*>(&HookUpdateModelWeight);
			VirtualProtect(&vtable[kApplyBodyMorphs], sizeof(void*) * 2, old, &old);
			logger::info("RaceMenu BodyMorph interface version {}: morph updates are watched", version);
			if (version >= 5) {
				reinterpret_cast<AddShapeCallbackFn>(vtable[kAddMorphShapeCallback])(morph, &OnRaceMenuShape, 0);
				logger::info("RaceMenu shape callback registered - the push is added inside RaceMenu's rebuilds if it calls back");
			} else {
				logger::info("RaceMenu interface older than version 5: no shape callback, pushes are reapplied after rebuilds");
			}
		}
	}
}
