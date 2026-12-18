#pragma once
// Bone weight matching: armor vertices near the body take the body's bone weights there, so the
// piece and the body move together in animations instead of drifting apart and clipping.

namespace DCF
{

	// Everything the weight results depend on besides the shapes (cache key).
	std::uint64_t WeightSettingsHash(const Settings& a_cfg);

	// Background thread: fills a_meshes[a_piece].weightPatch with the new weights.
	//  - only bones the piece and the body both use, compared by skeleton node, never by name
	//    (an armor's own physics copies of a bone are never taken for the body's);
	//  - the piece's weights on physics bones (DynamicBoneNames) and on bones the body does not
	//    use are kept as they are; vertices mostly on such bones are left alone;
	//  - where the body puts too much weight on bones the piece lacks (or physics bones), the
	//    vertex is left alone rather than given a partial copy;
	//  - full effect within the match distance of the body, fading out over the fade distance;
	//  - written only with bones the vertex's partitions can address, at most four.
	// Positions are not touched: vertex buffers hold bind-pose positions, so the new weights
	// move each vertex exactly as the body point under it moves.
	// Pieces with matchRegion set (crotch body weights) are matched only around their pushed
	// vertices in the crotch area: weighted to genital bones or to both thighs, or near a filler
	// shape (a_fillers: genital/anus shapes never pushed against), fading out over a few units.
	void ComputeWeights(std::vector<Mesh>& a_meshes, std::uint32_t a_piece, const std::vector<std::uint32_t>& a_refs, const Settings& a_cfg,
		const std::vector<std::uint32_t>& a_fillers);

	// Main thread. Writes a patch's new (a_ours) or original bytes into a partition and uploads
	// the changed vertex buffers.
	bool WriteWeights(RE::NiSkinPartition* a_part, const WeightPatch& a_p, bool a_ours, std::string& a_why);

	// Patched vertices whose bytes are not ours (another mod rewrote them); -1 when unreadable.
	int WeightsMissing(RE::NiSkinPartition* a_part, const WeightPatch& a_p);
}
