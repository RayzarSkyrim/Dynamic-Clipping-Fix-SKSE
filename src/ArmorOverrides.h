#pragma once
// Per-armor / per-shape modes, on/off toggles and painted keep-visible masks: the shared JSON file and the per-save layer.

namespace DCF
{

	// ---------------------------------------------------------------- per-armor / per-shape modes
	// Two layers:
	//   shared - DynamicClippingFix_Overrides.json, used by every save, keyed "Plugin.esp|LLLLLL"
	//            (load-order independent; enchanted variants fall back to their template armor)
	//   save   - the SKSE co-save, this save only; an entry here wins over the shared file
	// A shape/armor with no entry in either layer is Auto. Shape names are stored normalized:
	// form IDs embedded in runtime names, like "(FE6ED815)", become "(Plugin.esp|00D815)".

	enum class Mode : std::uint8_t
	{
		kAuto = 0,
		kHide = 1,  // hide the body under it
		kPush = 2,  // push it out of the body
		kOff = 3    // leave it alone
	};
	inline constexpr const char* kModeNames[] = { "Auto", "Hide body", "Push out", "Off" };

	enum class Source : std::uint8_t
	{
		kDefault,
		kShared,
		kSharedTemplate,  // shared entry of the template (unenchanted) armor
		kSave
	};
	inline constexpr const char* kSourceNames[] = { "default", "shared", "shared, from base armor", "this save" };

	// Which body mesh a mask was painted on. Bodies of different builds can share a shape name
	// (BaseShape for CBBE and BHUNP, UBE and UBE Necoco...), so the name alone is not enough.
	struct BodyId
	{
		std::uint32_t count = 0;  // vertices
		std::uint32_t tris = 0;   // triangles (0: unknown, older masks)
		std::uint64_t sig = 0;    // partitions and bone list fingerprint (0: unknown, older masks)
	};

	struct KeepMask
	{
		BodyId                     id;
		std::vector<std::uint32_t> verts;
		// usable on this body (older masks only know the vertex count)
		bool Fits(const BodyId& a_b) const
		{
			return id.count == a_b.count && (id.tris == 0 || id.tris == a_b.tris) && (id.sig == 0 || id.sig == a_b.sig);
		}
		bool Same(const BodyId& a_b) const { return id.count == a_b.count && id.tris == a_b.tris && id.sig == a_b.sig; }
	};

	// The mask stored for exactly this body (or an older mask of the same size, which it replaces).
	KeepMask* FindMask(std::vector<KeepMask>& a_list, const BodyId& a_b);

	void PutMask(std::vector<KeepMask>& a_list, KeepMask a_m);

	void EraseMask(std::map<std::string, std::vector<KeepMask>>& a_keep, const std::string& a_body, const BodyId& a_b);

	struct ArmorOverride
	{
		std::optional<Mode>         mode;  // none: inherit
		std::map<std::string, Mode> shapes;
		std::optional<bool>         enabled;  // fix on/off for the whole piece; none: inherit (on)
		std::map<std::string, bool> shapeEnabled;
		std::optional<bool>         weights;  // bone weight matching for the whole piece; none: the main setting
		std::map<std::string, bool> shapeWeights;  // per shape; none: the piece's setting
		// painted "keep visible" masks, per body shape name ("BaseShape", "3BA", ...): body vertex
		// numbers never hidden while this piece is worn
		std::map<std::string, std::vector<KeepMask>> keep;  // one mask per body build under each name
		std::string                                  name;  // shared file only: readable name
	};

	bool EmptyOverride(const ArmorOverride& a_o);

	// "0-5,9,12-20"
	std::string RangesToText(const std::vector<std::uint32_t>& a_sorted);

	std::vector<std::uint32_t> TextToRanges(const std::string& a_text);

	struct Resolved
	{
		Mode   mode = Mode::kAuto;
		Source source = Source::kDefault;
	};

	extern std::mutex                                g_ovLock;
	extern std::map<RE::FormID, ArmorOverride>       g_overrides;
	extern std::map<std::string, ArmorOverride>      g_shared;

	// shared per-actor fix settings ("actors" by reference, "actorBases" by base NPC); under g_ovLock
	struct SharedActor
	{
		std::string name;  // readable name
		bool        on = true;
	};
	extern std::map<std::string, SharedActor> g_sharedActorRefs;
	extern std::map<std::string, SharedActor> g_sharedActorBases;
	inline constexpr std::uint32_t                   kRecordOverrides = 'OVRD';
	inline constexpr std::uint32_t                   kOverridesVersion = 7;
	extern std::atomic<bool>                         g_editShared;

	std::string FormKey(const RE::TESForm* a_form);

	// "(FE6ED815)" -> "(Some Plugin.esp|00D815)" for every resolvable 8-digit form ID in parentheses.
	std::string NormalizeShapeName(const std::string& a_raw);

	const RE::TESForm* TemplateOf(const RE::TESForm* a_item);

	// caller holds g_ovLock
	const ArmorOverride* SharedFor(const RE::TESForm* a_item, bool& a_viaTemplate);

	Resolved SharedShapeLocked(const RE::TESForm* a_item, const std::string& a_shape);

	Resolved SharedArmorLocked(const RE::TESForm* a_item);

	struct ResolvedOn
	{
		bool   on = true;
		Source source = Source::kDefault;
	};

	ResolvedOn SharedShapeOnLocked(const RE::TESForm* a_item, const std::string& a_shape);

	ResolvedOn SharedArmorOnLocked(const RE::TESForm* a_item);

	// Bone weight matching: shape setting, else the piece's, else the main setting. Each level
	// takes this save's entry first, then the shared file's.
	struct ResolvedWeights
	{
		bool   on = false;
		Source source = Source::kDefault;  // where the deciding entry is (kDefault: the main setting)
		int    level = 0;                  // 0 main setting, 1 piece, 2 shape
	};

	struct OwnWeights
	{
		std::optional<bool> on;  // none: no entry at this level
		Source              source = Source::kDefault;
	};

	OwnWeights PieceWeights(const RE::TESForm* a_item);

	OwnWeights ShapeWeights(const RE::TESForm* a_item, const std::string& a_shape);

	ResolvedWeights ResolveWeights(const RE::TESForm* a_item, const std::string& a_shape, bool a_global);

	ResolvedOn ResolveShapeOn(const RE::TESForm* a_item, const std::string& a_shape);

	ResolvedOn ResolveArmorOn(const RE::TESForm* a_item);

	struct ResolvedKeep
	{
		bool                       has = false;
		std::uint32_t              count = 0;
		std::vector<std::uint32_t> keep;
		Source                     source = Source::kDefault;
		std::uint32_t              others = 0;  // masks stored for other bodies with this name
	};

	// The piece's mask for this body (name and build); this save's mask wins over the shared one.
	ResolvedKeep ResolveKeep(const RE::TESForm* a_item, const std::string& a_body, const BodyId& a_id);

	// Main thread: identity of an attached body shape, unaffected by morphs and by our culling.
	BodyId BodyIdOf(RE::BSGeometry* a_geom);

	Resolved ResolveShape(const RE::TESForm* a_item, const std::string& a_shape);

	Resolved ResolveArmor(const RE::TESForm* a_item);

	// ---- shared file

	std::filesystem::path SharedPath();

	std::optional<Mode> ModeFromText(std::string a_text);

	void LoadShared();

	// caller holds g_ovLock
	void WriteSharedLocked();

	// ---- edits (menu)

	// caller holds g_ovLock
	void PruneLocked(RE::FormID a_form, const RE::TESForm* a_item, const std::string& a_key);

	ArmorOverride& TargetLocked(const RE::TESForm* a_item, bool a_shared);

	bool CanShare(const RE::TESForm* a_item);

	void SetShapeMode(const RE::TESForm* a_item, const std::string& a_shape, Mode a_mode);

	// Shapes that had the armor's previous mode follow it to the new one; the others keep theirs.
	void SetArmorMode(const RE::TESForm* a_item, Mode a_mode, const std::vector<std::string>& a_shapes);

	void SetShapeOn(const RE::TESForm* a_item, const std::string& a_shape, bool a_on);

	void SetArmorOn(const RE::TESForm* a_item, bool a_on);

	// Bone weight matching for a piece / shape: on, off, or none (follow the next level up).
	void SetArmorWeights(const RE::TESForm* a_item, std::optional<bool> a_on);

	void SetShapeWeights(const RE::TESForm* a_item, const std::string& a_shape, std::optional<bool> a_on);

	void SetKeep(const RE::TESForm* a_item, const std::string& a_body, const BodyId& a_id, std::vector<std::uint32_t> a_keep);

	// This save's settings for the piece are dropped: it follows the shared file again.
	void ResetPieceToShared(const RE::TESForm* a_item);

	// The piece's current modes (whatever their source) become its shared settings.
	void SavePieceToShared(const RE::TESForm* a_item, const std::vector<std::string>& a_shapes);
}
