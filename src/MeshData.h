#pragma once
// Reading skinned meshes: vertex layouts, snapshots of a shape (Capture) and decoding them into the bind pose (Decode).

namespace DCF
{

	// ---------------------------------------------------------------- mesh layout

	// A skin partition stores its vertices either as one block shared by all partitions
	// (global indices) or as one block per partition. Both are handled as a list of blocks;
	// a mesh vertex is (block, index in block).
	struct Block
	{
		std::uint32_t      partition = 0;
		std::uint8_t*      raw = nullptr;
		std::uint32_t      count = 0;
		std::uint32_t      offset = 0;      // first mesh vertex of this block
		bool               localIndices = false;  // indices and vertexMap are partition-local
		RE::ID3D11Buffer*  vertexBuffer = nullptr;
	};

	struct Layout
	{
		bool               shared = true;
		std::uint32_t      stride = 0;
		bool               fullPrec = false;
		bool               hasSkin = false;
		std::uint32_t      skinOffset = 0;
		std::uint32_t      globalCount = 0;
		std::uint32_t      total = 0;  // mesh vertices
		std::vector<Block> blocks;
		std::vector<std::uint32_t> partBlock;  // partition -> block
	};

	std::uint64_t RawDesc(const RE::BSGraphics::VertexDesc& a_desc);

	bool BuildLayout(RE::NiSkinPartition* a_part, Layout& a_out, std::string& a_why);

	Vec ReadPos(const Layout& a_l, const Block& a_b, std::uint32_t a_i);

	void WritePos(const Layout& a_l, const Block& a_b, std::uint32_t a_i, const Vec& a_v);

	// ---------------------------------------------------------------- mesh snapshots

	enum class Role
	{
		kCullBody,   // body inside the torso piece: covered triangles get hidden
		kCover,      // torso piece shapes that cover the body
		kReference,  // skin shapes used as the body surface for inflation
		kInflate     // pieces pushed out of the body
	};

	inline constexpr float kFar = 1e9f;

	extern thread_local bool t_quiet;

	// What a change looked like, so a replaced shape can be checked for it later.
	struct PushSample
	{
		std::uint32_t block;
		std::uint32_t local;
		Vec           before;
		Vec           after;
	};

	// Skinning bytes of one vertex as the GPU reads them: four half-float weights, then four
	// bone indices (into the partition's bone list or the skin's, see Mesh::vfmt).
	using SkinBytes = std::array<std::uint8_t, 12>;

	// Bone weights this plugin wrote into a shape: the vertices changed, their new bytes and
	// the bytes they had before (to check, put back or undo the change).
	struct WeightPatch
	{
		std::vector<std::uint32_t> verts;  // mesh vertex numbers, ascending
		std::vector<SkinBytes>     ours;
		std::vector<SkinBytes>     orig;
		bool Empty() const { return verts.empty(); }
	};

	struct Mesh
	{
		RE::NiPointer<RE::BSGeometry>      geom;
		RE::NiPointer<RE::NiSkinInstance>  skin;
		RE::NiPointer<RE::NiSkinPartition> base;        // partition the result is built from
		RE::NiSkinPartition*               expected{};  // partition attached when the snapshot was taken
		std::string                        name;
		Role                               role{};
		std::vector<Vec>                   world;  // posed positions
		std::vector<Mat3>                  rot;    // blended skin rotation (inflate only)
		std::vector<std::array<const char*, 4>> bones;  // main bones of each vertex (pooled names)
		std::vector<std::array<std::uint32_t, 3>> tris;
		// results
		std::vector<std::uint8_t> culled;  // per triangle (cull body)
		std::vector<Vec>          disp;    // per vertex world displacement (inflate)
		std::uint32_t             changed = 0;
		double                    ms = 0.0;
		bool                      fullPrec = false;  // position encoding chosen by Snapshot
		std::vector<std::pair<std::uint32_t, std::uint32_t>> culledRefs;  // (partition, triangle) samples
		std::vector<PushSample>   samples;
		std::vector<Vec>          localPush;  // per vertex, in vertex-buffer space (inflate), as written
		bool                      refresh = false;  // recomputed after a morph change: written into the attached shape
		bool                      torsoCover = false;  // cover from the slot 32 piece: original (looser) culling rules
		std::vector<std::uint32_t> gidx;  // shape vertex number of each mesh vertex (same in every partition copy)
		std::uint32_t             vertexCount = 0;
		std::vector<Vec>          posed;  // world positions in the current pose (only when asked for)
		std::vector<std::array<std::pair<std::uint16_t, float>, 4>> wts;  // skin bone + weight (only when asked for)
		std::vector<const void*>  boneNode;  // skeleton node of each skin bone (identity across shapes)
		std::vector<const char*>  boneName;  // pooled name of each skin bone
		// bone weight matching (only when asked for)
		bool                      matchWeights = false;  // compute new weights for this shape
		std::uint8_t              vfmt = 0;  // vertex bone indices: 0 unknown (not changed), 1 partition bone lists, 2 skin bone list
		std::vector<SkinBytes>    origSkin;  // per vertex, as read
		std::vector<std::uint32_t> wgroup;   // vertex -> slot in a GPU buffer (copies sharing it get the same weights)
		std::vector<std::vector<std::uint16_t>> groupParts;  // slot -> partitions drawing it
		std::vector<std::vector<std::uint16_t>> partBones;   // partition -> its bone list
		std::shared_ptr<WeightPatch> weightPatch;  // result
		std::uint32_t             weightChanged = 0;
		bool                      matchRegion = false;  // weights matched only in the pushed crotch area
		// lid closing an opening in a body shape (pushing only; no game shape behind it)
		std::int32_t              patchOf = -1;    // body mesh the opening is in
		std::uint32_t             patchTri = 0;    // a body triangle on the opening's edge (orientation)
		std::vector<std::pair<std::uint32_t, std::uint8_t>> patchRim;  // body triangle + edge bit along the opening (closed by the lid)
	};

	// Largest bounding-box side of a set of points; negative when any point is not finite.
	float Extent(const std::vector<Vec>& a_pts);

	bool Plausible(float a_extent);

	enum class WeightSource
	{
		kSkinData,     // NiSkinData per-bone vertex lists (global vertex indices)
		kVertexLocal,  // vertex block weights, bone indices into the partition's bone list
		kVertexGlobal  // vertex block weights, bone indices into the skin's bone list
	};

	const char* SourceName(WeightSource a_s);

	// ---- reading a shape happens in two steps:
	// Capture (main thread, quick): copies the raw bytes, index lists, bone transforms and weights.
	// Decode (background thread): turns the copy into bind-pose positions, bones and triangles.

	struct RawPart
	{
		std::uint32_t              triangles = 0;
		std::vector<std::uint16_t> idx;    // triangles * 3
		std::vector<std::uint16_t> bones;  // partition bone list
		std::vector<std::uint16_t> vmap;   // partition vertex map
	};

	struct RawBone
	{
		RE::NiTransform t;  // bone world * skin-to-bone
		bool            ok = false;
		const char*     name = nullptr;
		const void*     node = nullptr;  // the skeleton node itself
	};

	struct RawShape
	{
		RE::NiPointer<RE::BSGeometry>      geom;
		RE::NiPointer<RE::NiSkinInstance>  skin;
		RE::NiPointer<RE::NiSkinPartition> base;
		RE::NiSkinPartition*               expected{};
		std::string                        name;
		Role                               role{};
		bool                               refresh = false;
		bool                               torsoCover = false;
		Layout                             L;
		std::vector<std::vector<std::uint8_t>> blockData;  // own copy of each vertex block
		std::vector<RawPart>               parts;
		std::vector<RawBone>               bones;
		std::vector<std::vector<RE::NiSkinData::BoneVertData>> weights;  // per bone
		RE::NiTransform                    rootParentToSkin;
		std::vector<Vec>                   minus;  // push already in the shape, taken off when decoding
		std::uint32_t                      vertexCount = 0;  // the shape's own vertex count
		bool                               wantPosed = false;  // keep posed (world) positions (mask painting)
		bool                               wantWeights = false;  // keep each vertex's main bone weights (mask painter posing, weight matching)
		bool                               matchWeights = false;  // new bone weights are computed for this shape
		bool                               matchRegion = false;   // ... only in the pushed crotch area
	};

	// Main thread only: copies what Decode needs. No conversions here.
	// a_skinOrig: bone weights this plugin wrote into a_base, put back to the original in the copy.
	bool Capture(RE::BSGeometry* a_geom, RE::NiSkinPartition* a_base, Role a_role, RawShape& a_out, std::string& a_why,
		const std::vector<Vec>* a_minus = nullptr, const WeightPatch* a_skinOrig = nullptr);

	// Writes a patch's new (a_ours) or original bytes into the vertex blocks of a layout. No upload.
	void ApplyPatchBytes(const Layout& a_l, const WeightPatch& a_p, bool a_ours);

	// Any thread: every way the data could be laid out is tried; only a result with a believable
	// size is used.
	bool Decode(RawShape& a_raw, Mesh& a_out, std::string& a_why);
}
