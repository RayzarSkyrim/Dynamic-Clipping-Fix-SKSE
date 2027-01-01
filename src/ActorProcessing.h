#pragma once
// Per-actor processing: classifying worn shapes, background jobs, applying and verifying results.

namespace DCF
{

	// ---------------------------------------------------------------- per-actor processing

	// One record per shape this plugin changed. Shapes are changed once per lifetime, always
	// built from the partition they had before; a shape another mod has since replaced is left alone.
	struct Modified
	{
		RE::NiPointer<RE::BSGeometry>      geom;
		RE::NiPointer<RE::NiSkinInstance>  skin;
		RE::NiPointer<RE::NiSkinPartition> original;
		RE::NiPointer<RE::NiSkinPartition> ours;
		Role                               role{};
		bool                               fullPrec = false;
		bool                               adopted = false;  // another mod's rebuild that kept our change
		std::vector<std::pair<std::uint32_t, std::uint32_t>> culledRefs;
		std::vector<PushSample>            samples;
		std::vector<Vec>                   localPush;        // inflate: what was added, per vertex
		bool                               inPlace = false;  // push written into another mod's rebuild
		std::uint64_t                      coverSig = 0;     // cull: which shapes were hiding the body
		bool                               provisional = false;  // cull: from an early pass, the next normal pass computes it again
		std::shared_ptr<const WeightPatch> weights;          // bone weights written into the shape (push out and hide-body pieces)
	};

	struct ActorState
	{
		std::vector<Modified> mods;
		std::uint32_t         generation = 0;
		std::uint32_t         jobGeneration = 0;  // the computation "busy" stands for
		bool                  busy = false;
		bool                  pending = false;
		bool                  pendingForce = false;
		int                   retries = 0;  // passes redone because another mod replaced shapes mid-compute
		int                   redos = 0;    // passes redone because another mod replaced shapes afterwards
		std::chrono::steady_clock::time_point lastRedo{};
		std::optional<std::uint64_t>          morphHash;  // body morph values the current results were made for
	};

	extern std::unordered_map<RE::FormID, ActorState> g_states;

	extern std::vector<std::pair<std::chrono::steady_clock::time_point, RE::NiPointer<RE::NiSkinPartition>>> g_graveyard;

	void Bury(const RE::NiPointer<RE::NiSkinPartition>& a_part);

	void BuryMod(const Modified& a_mod);

	void PurgeGraveyard();

	Modified* FindMod(ActorState& a_state, RE::BSGeometry* a_geom);

	bool Upload(RE::ID3D11Buffer* a_buffer, const void* a_data, std::uint32_t a_size);

	bool PushInPlace(RE::NiSkinPartition* a_part, bool a_fullPrec, const std::vector<Vec>& a_push, float a_sign, std::string& a_why);

	// Whether the push recorded in a record's samples is still in a shape. Another mod can write
	// fresh vertex positions into the same shape (RaceMenu without the shape callback): the
	// partition stays the same object, but our push is gone.
	enum class PushPresence
	{
		kUnknown,
		kPresent,
		kMissing
	};
	PushPresence CheckPush(RE::NiSkinPartition* a_part, bool a_fullPrec, const std::vector<PushSample>& a_samples);

	// Samples of where the pushed vertices sit now, with the push included.
	std::vector<PushSample> SampleAfterPush(RE::NiSkinPartition* a_part, bool a_fullPrec, const std::vector<Vec>& a_push);

	// Puts a record's push back when another mod rewrote its attached shape in place without it.
	bool RestorePushIfLost(Modified& a_mod);

	// Puts a record's bone weights back when the attached shape no longer has them.
	bool RestoreWeightsIfLost(Modified& a_mod);

	// Hands a record's push and bone weights to the RaceMenu shape callback (or withdraws them).
	void PublishMod(const Modified& a_mod);

	void RevertMod(Modified& a_mod);

	void SetTracked(RE::FormID a_id, bool a_tracked);

	// Puts an actor's shapes back and drops its record. a_unloaded: its 3D is gone already.
	void RevertActor(RE::FormID a_id, bool a_unloaded = false);

	bool HasLightingShader(RE::BSGeometry* a_geom);
	bool IsSkinShape(RE::BSGeometry* a_geom);

	bool SkipSlot(std::uint32_t a_index);

	struct Candidate
	{
		RE::BSGeometry*    geom;
		Role               role;
		bool               torso = false;  // shape of the slot 32 piece
		const RE::TESForm* item = nullptr;  // armor it belongs to
		bool               weights = false;  // bone weights matched to the body (push out and hide-body pieces)
	};

	bool Modifies(Role a_role);

	// See-through: alpha blending or alpha testing set, or the material is less than fully opaque.
	std::string AlphaInfo(RE::BSGeometry* a_geom);

	bool IsSeeThrough(RE::BSGeometry* a_geom);

	// What the menu shows for one shape.
	struct ShapeEntry
	{
		RE::BSGeometry* geom = nullptr;
		RE::TESForm*    item = nullptr;  // armor it belongs to
		bool            skin = false;    // body part (skin shader / body shape)
		bool            seeThrough = false;
		std::string     alphaInfo;
		Mode            mode = Mode::kAuto;  // chosen mode (Auto when nothing is set)
		Source          source = Source::kDefault;
		bool            on = true;  // fix switched on for this shape
		Source          onSource = Source::kDefault;
		std::string     key;  // normalized shape name, as stored
		Role            role = Role::kReference;
		bool            weights = false;  // bone weight matching on for it (whatever its role)
		bool            used = true;     // false: left alone
		bool            torso = false;   // belongs to the slot 32 piece
		std::string     reason;
		std::string     reasonUi;  // the reason in the menu language
	};

	// Body shape(s) among an item's shapes: by name, else the largest skin shape, else a
	// non-skin shape with a body name.
	std::vector<RE::BSGeometry*> FindBodies(const std::vector<RE::BSGeometry*>& a_skin, const std::vector<RE::BSGeometry*>& a_other,
		const std::vector<std::string>& a_bodyNames, bool a_allowLargest);

	// a_log: filled with one line per worn piece, for the log.
	std::vector<Candidate> Classify(RE::Actor* a_actor, const Settings& a_cfg, std::vector<ShapeEntry>* a_list = nullptr, std::vector<std::string>* a_log = nullptr);

	extern std::unordered_map<RE::FormID, std::uint64_t> g_loggedShapes;

	struct Job
	{
		RE::FormID        actor;
		std::uint32_t     generation;
		Settings          cfg;
		std::vector<Mesh> meshes;
		std::vector<RawShape> raws;  // decoded into meshes on the worker thread
		bool              refresh = false;
		bool              quiet = false;  // per-shape details are not logged
		std::uint64_t     coverSig = 0;
		bool              early = false;  // armor was just taken off or swapped
		std::unordered_set<std::uint32_t> keep;  // painted body vertex numbers never hidden (worn pieces)
		std::uint32_t                     keepCount = 0;
	};

	// Whether a record's attached shape (ours, or another mod's rebuild carrying our change) can be
	// recomputed and updated where it is.
	bool CanRefresh(const Modified& a_m);

	// Puts a culled shape's hidden triangles back in its CPU index data while it is read, then
	// restores them (the GPU copy is not touched).
	struct IndexRestore
	{
		std::vector<std::vector<std::uint16_t>> saved;
		RE::NiSkinPartition*                    cur = nullptr;
		explicit IndexRestore(const Modified* a_m)
		{
			if (!a_m) {
				return;
			}
			cur = a_m->ours.get();
			auto* org = a_m->original.get();
			saved.resize(cur->numPartitions);
			for (std::uint32_t p = 0; p < cur->numPartitions; ++p) {
				auto&      cp = cur->partitions[p];
				const auto n = cp.triangles * 3u;
				saved[p].assign(cp.buffData->rawIndexData, cp.buffData->rawIndexData + n);
				std::memcpy(cp.buffData->rawIndexData, org->partitions[p].buffData->rawIndexData, n * sizeof(std::uint16_t));
			}
		}
		~IndexRestore()
		{
			if (!cur) {
				return;
			}
			for (std::uint32_t p = 0; p < cur->numPartitions; ++p) {
				std::memcpy(cur->partitions[p].buffData->rawIndexData, saved[p].data(), saved[p].size() * sizeof(std::uint16_t));
			}
		}
		IndexRestore(const IndexRestore&) = delete;
		IndexRestore& operator=(const IndexRestore&) = delete;
	};

	// Writes a recomputed push into the attached shape: the old push is replaced by the new one.
	bool RefreshPush(Mesh& a_m, Modified& a_mod, float a_maxPush, std::string& a_why);

	// Writes a recomputed set of hidden triangles into the attached shape.
	bool RefreshCull(Mesh& a_m, Modified& a_mod, std::string& a_why);

	std::optional<std::uint64_t> MorphHash(RE::Actor* a_actor);
	void ScheduleRefresh(RE::FormID a_id);

	void FinishJob(std::shared_ptr<Job> a_job);
	void Schedule(RE::FormID a_id, int a_delayMs, bool a_force = false);
	void ScheduleVerify(RE::FormID a_id);
	bool TakeEventReset(RE::FormID a_id);
	bool TakeMorphReset(RE::FormID a_id);

	// a_force: rebuild shapes already changed (settings changed / reapply), from their originals.
	// a_refresh: body morphs changed - shapes already changed are recomputed and updated in place.
	// a_early: armor was just taken off - only the hidden body triangles are brought up to date.
	void ProcessActor(RE::FormID a_id, bool a_force, bool a_refresh = false, bool a_early = false);

	void FinishJob(std::shared_ptr<Job> a_job);

	// Any thread: hands a computed result to the main thread, which applies them spread over frames.
	void QueueFinished(std::shared_ptr<Job> a_job);

	// ---------------------------------------------------------------- scheduling

	// True when the shape another mod attached still contains our change.
	bool Retained(const Modified& a_m, RE::NiSkinPartition* a_cur);

	// Main thread, a few times after each change: another mod (e.g. body morphs) may rebuild a
	// shape we changed. Its rebuild is adopted when it kept our change, otherwise the shape is redone
	// from that rebuild. Limited, so it cannot turn into an update loop.
	void Verify(RE::FormID a_id);

	// Actors with changed shapes (any thread). Used by the events that can make another mod rebuild
	// shapes: equipping, closing inventory-type menus, OBody's morph update and 3D updates.
	extern std::mutex           g_trackedLock;
	extern std::set<RE::FormID> g_tracked;

	void SetTracked(RE::FormID a_id, bool a_tracked);

	bool IsTracked(RE::FormID a_id);

	std::vector<RE::FormID> TrackedActors();
}
