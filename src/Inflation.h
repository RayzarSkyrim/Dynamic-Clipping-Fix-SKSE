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
	};

	RefData BuildRefData(const Mesh& a_ref);

	void ComputeInflate(std::vector<Mesh>& a_meshes, std::uint32_t a_piece, const std::vector<std::uint32_t>& a_refs, const Settings& a_cfg,
		const std::vector<RefData>& a_refData);
}
