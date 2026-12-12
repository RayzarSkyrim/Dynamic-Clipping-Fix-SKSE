#pragma once
// Hide body: finds the body triangles covered by a piece.

namespace DCF
{

	// ---------------------------------------------------------------- culling

	void ComputeCull(std::vector<Mesh>& a_meshes, std::uint32_t a_body, const std::vector<std::uint32_t>& a_covers, const Settings& a_cfg,
		const std::unordered_set<std::uint32_t>* a_keep = nullptr, std::uint32_t a_keepCount = 0);
}
