#pragma once
// Result cache and writing results into private copies of the shapes (GPU upload included).

namespace DCF
{

	// ---------------------------------------------------------------- result cache

	std::uint64_t HashMix(std::uint64_t a_h, std::uint64_t a_v);

	std::uint64_t HashFloats(std::initializer_list<float> a_values);

	std::uint64_t HashMesh(const Mesh& a_m);

	struct CacheEntry
	{
		std::vector<std::uint8_t> culled;
		std::vector<Vec>          disp;
		std::uint32_t             changed = 0;
		std::shared_ptr<WeightPatch> weights;
		std::uint32_t             weightChanged = 0;
	};

	extern std::mutex                                     g_cacheLock;
	extern std::unordered_map<std::uint64_t, CacheEntry>  g_cache;

	bool CacheGet(std::uint64_t a_key, Mesh& a_m);

	void CachePut(std::uint64_t a_key, const Mesh& a_m);

	// ---------------------------------------------------------------- applying results

	// The renderer's lock guards the shared D3D11 context; RaceMenu takes the same lock around its
	// buffer updates. Recursive, so nesting is fine.
	struct RenderLock
	{
		::CRITICAL_SECTION* cs = nullptr;
		::CRITICAL_SECTION* skin = nullptr;
		explicit RenderLock(RE::NiSkinInstance* a_skin = nullptr)
		{
			if (auto r = RE::BSGraphics::Renderer::GetSingleton()) {
				cs = reinterpret_cast<::CRITICAL_SECTION*>(&r->GetLock());
				::EnterCriticalSection(cs);
			}
			if (a_skin && !REL::Module::IsVR()) {  // NiSkinInstance::lock at 0x60 (not in VR)
				skin = reinterpret_cast<::CRITICAL_SECTION*>(reinterpret_cast<std::uintptr_t>(a_skin) + 0x60);
				::EnterCriticalSection(skin);
			}
		}
		~RenderLock()
		{
			if (skin) {
				::LeaveCriticalSection(skin);
			}
			if (cs) {
				::LeaveCriticalSection(cs);
			}
		}
		RenderLock(const RenderLock&) = delete;
		RenderLock& operator=(const RenderLock&) = delete;
	};

	bool Upload(RE::ID3D11Buffer* a_buffer, const void* a_data, std::uint32_t a_size);

	void Bury(const RE::NiPointer<RE::NiSkinPartition>& a_part);

	// Groups the vertex blocks by GPU buffer and returns one block per buffer to upload. Partitions
	// that keep their own full CPU copy of the vertices but draw from one shared GPU buffer get a
	// single push per vertex, written into every copy: the push of a copy whose partition draws the
	// vertex wins (the largest if several do). Blocks with partition-local vertices that share a
	// buffer are refused.
	bool UnifySharedCopies(RE::NiSkinPartition* a_part, const Layout& a_l, std::vector<Vec>* a_push, std::vector<const Block*>& a_uploads, std::string& a_why);

	// Builds a modified deep copy of the mesh's base partition and attaches it.
	bool ApplyMesh(Mesh& a_m, float a_maxPush, std::string& a_why);

	// Adds (a_sign 1) or removes (-1) a recorded push directly in a partition another mod has just
	// built for this actor (RaceMenu morphs build a fresh copy each time). No new copy or GPU buffers.
	bool PushInPlace(RE::NiSkinPartition* a_part, bool a_fullPrec, const std::vector<Vec>& a_push, float a_sign, std::string& a_why);

	// Sends a shape's CPU index data to its GPU index buffers, so what is drawn matches what we
	// checked (used when another mod's rebuild is adopted).
	bool ReuploadIndices(RE::NiSkinPartition* a_part);
}
