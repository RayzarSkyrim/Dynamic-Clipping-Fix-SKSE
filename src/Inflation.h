#pragma once
// Push out: moves a piece out of the body where it dips into or touches it.

namespace DCF
{

	// ---------------------------------------------------------------- inflation

	// Which way is "out" for a body surface. Decided per connected piece of the mesh (each hand,
	// the body...), measured around that piece's own centre: one sign for a whole mesh fails for
	// meshes made of several open parts, such as a pair of hands open at the wrists.
	struct RefData
	{
		std::vector<float> triOrient;  // +1 / -1 per triangle
		std::vector<Vec>   vnormal;    // outward vertex normals
		// per triangle, bit e set: edge e (corner e to corner e+1) is open - used by this triangle
		// only (the rim of a partial body piece such as a thigh-only shape)
		std::vector<std::uint8_t> openEdges;
	};

	RefData BuildRefData(const Mesh& a_ref);

	// Openings in body shapes that are filled by shapes never pushed against (genital and anus
	// shapes): each is closed with a flat lid of triangles, appended to a_meshes as a body surface
	// (role kReference, no game shape behind it) and to a_refs. Pieces are then pushed over the
	// opening instead of into it. Returns how many openings were closed.
	std::uint32_t AddHolePatches(std::vector<Mesh>& a_meshes, std::vector<std::uint32_t>& a_refs, const std::vector<std::uint32_t>& a_fillers);

	// A lid is flat, so its outward side is taken from the body triangle on its edge.
	void FinishPatchRefData(const std::vector<Mesh>& a_meshes, std::vector<RefData>& a_refData);

	void ComputeInflate(std::vector<Mesh>& a_meshes, std::uint32_t a_piece, const std::vector<std::uint32_t>& a_refs, const Settings& a_cfg,
		const std::vector<RefData>& a_refData);
}
