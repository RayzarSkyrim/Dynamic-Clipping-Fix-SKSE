#pragma once
// Spatial grid and surface helpers shared by culling and inflation.

namespace DCF
{

	// ---------------------------------------------------------------- spatial grid

	struct TriRef
	{
		std::uint32_t mesh;
		std::uint32_t tri;
	};

	class Grid
	{
	public:
		explicit Grid(float a_cell) :
			cell_(std::max(a_cell, 0.25f)) {}

		void Add(const Vec& a_min, const Vec& a_max, TriRef a_ref)
		{
			auto lo = Cell(a_min), hi = Cell(a_max);
			if ((hi[0] - lo[0]) > 16 || (hi[1] - lo[1]) > 16 || (hi[2] - lo[2]) > 16) {
				++skipped_;  // stretched triangle
				return;
			}
			for (auto x = lo[0]; x <= hi[0]; ++x) {
				for (auto y = lo[1]; y <= hi[1]; ++y) {
					for (auto z = lo[2]; z <= hi[2]; ++z) {
						auto& c = cells_[Key(x, y, z)];
						c.push_back(a_ref);
						maxCell_ = std::max(maxCell_, c.size());
					}
				}
			}
		}

		template <class F>
		void Query(const Vec& a_min, const Vec& a_max, F&& a_fn) const
		{
			auto lo = Cell(a_min), hi = Cell(a_max);
			for (auto x = lo[0]; x <= hi[0]; ++x) {
				for (auto y = lo[1]; y <= hi[1]; ++y) {
					for (auto z = lo[2]; z <= hi[2]; ++z) {
						auto it = cells_.find(Key(x, y, z));
						if (it != cells_.end()) {
							for (auto& r : it->second) {
								a_fn(r);
							}
						}
					}
				}
			}
		}

		std::size_t MaxCell() const { return maxCell_; }
		std::size_t Skipped() const { return skipped_; }

	private:
		std::array<std::int64_t, 3> Cell(const Vec& v) const
		{
			return { static_cast<std::int64_t>(std::floor(v.x / cell_)), static_cast<std::int64_t>(std::floor(v.y / cell_)),
				static_cast<std::int64_t>(std::floor(v.z / cell_)) };
		}
		static std::uint64_t Key(std::int64_t x, std::int64_t y, std::int64_t z)
		{
			constexpr std::int64_t o = 1 << 20;
			return (static_cast<std::uint64_t>(x + o) & 0x1FFFFF) | ((static_cast<std::uint64_t>(y + o) & 0x1FFFFF) << 21) |
			       ((static_cast<std::uint64_t>(z + o) & 0x1FFFFF) << 42);
		}

		float                                                  cell_;
		std::unordered_map<std::uint64_t, std::vector<TriRef>> cells_;
		std::size_t                                            maxCell_ = 0;
		std::size_t                                            skipped_ = 0;
	};

	bool TriUsable(const Mesh& a_m, const std::array<std::uint32_t, 3>& a_t);

	// Cell size from the meshes' typical edge length, so dense meshes do not pile up in a few cells.
	float CellSize(const std::vector<Mesh>& a_meshes, const std::vector<std::uint32_t>& a_ids, float a_reach);

	void AddMeshToGrid(Grid& a_grid, const std::vector<Mesh>& a_meshes, std::uint32_t a_mi);

	// Welds vertices that share a position (UV seams, partition copies) so neighbourhoods cross them.
	struct Welded
	{
		std::vector<std::uint32_t>                                id;  // vertex -> welded id
		std::vector<Vec>                                          pos;
		std::vector<std::vector<std::pair<std::uint32_t, float>>> adj;
	};

	Welded Weld(const Mesh& a_m);

	// Multi-source shortest distance over the mesh surface.
	std::vector<float> SurfaceDistance(const Welded& a_w, const std::vector<std::uint32_t>& a_sources, float a_limit,
		std::vector<std::uint32_t>* a_nearestSource = nullptr);
}
