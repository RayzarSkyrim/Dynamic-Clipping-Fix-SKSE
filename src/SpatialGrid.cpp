// Spatial grid and surface helpers shared by culling and inflation.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	bool TriUsable(const Mesh& a_m, const std::array<std::uint32_t, 3>& a_t)
	{
		return a_m.world[a_t[0]].x < kFar && a_m.world[a_t[1]].x < kFar && a_m.world[a_t[2]].x < kFar;
	}

	// Cell size from the meshes' typical edge length, so dense meshes do not pile up in a few cells.
	float CellSize(const std::vector<Mesh>& a_meshes, const std::vector<std::uint32_t>& a_ids, float a_reach)
	{
		double        sum = 0.0;
		std::uint64_t n = 0;
		for (auto id : a_ids) {
			const auto& m = a_meshes[id];
			for (std::size_t t = 0; t < m.tris.size(); t += 7) {
				if (!TriUsable(m, m.tris[t])) {
					continue;
				}
				sum += (m.world[m.tris[t][0]] - m.world[m.tris[t][1]]).Len();
				++n;
			}
		}
		const float edge = n ? static_cast<float>(sum / n) : 1.0f;
		return std::clamp(std::max(edge * 2.0f, a_reach * 0.5f), 0.25f, 8.0f);
	}

	void AddMeshToGrid(Grid& a_grid, const std::vector<Mesh>& a_meshes, std::uint32_t a_mi)
	{
		const auto& m = a_meshes[a_mi];
		for (std::uint32_t t = 0; t < m.tris.size(); ++t) {
			if (!TriUsable(m, m.tris[t])) {
				continue;
			}
			const auto& a = m.world[m.tris[t][0]];
			const auto& b = m.world[m.tris[t][1]];
			const auto& c = m.world[m.tris[t][2]];
			Vec         mn{ std::min({ a.x, b.x, c.x }), std::min({ a.y, b.y, c.y }), std::min({ a.z, b.z, c.z }) };
			Vec         mx{ std::max({ a.x, b.x, c.x }), std::max({ a.y, b.y, c.y }), std::max({ a.z, b.z, c.z }) };
			a_grid.Add(mn, mx, { a_mi, t });
		}
	}

	Welded Weld(const Mesh& a_m)
	{
		Welded                                           w;
		std::unordered_map<std::uint64_t, std::uint32_t> map;
		w.id.resize(a_m.world.size());
		for (std::uint32_t i = 0; i < a_m.world.size(); ++i) {
			const auto& p = a_m.world[i];
			if (p.x >= kFar) {
				w.id[i] = static_cast<std::uint32_t>(w.pos.size());
				w.pos.push_back(p);  // unweighted vertices stay on their own
				continue;
			}
			auto       q = [](float f) { return static_cast<std::uint64_t>(std::llround(static_cast<double>(f) * 200.0)) & 0x1FFFFF; };
			const auto key = q(p.x) | (q(p.y) << 21) | (q(p.z) << 42);
			auto [it, inserted] = map.try_emplace(key, static_cast<std::uint32_t>(w.pos.size()));
			if (inserted) {
				w.pos.push_back(p);
			}
			w.id[i] = it->second;
		}
		w.adj.resize(w.pos.size());
		std::unordered_set<std::uint64_t> seen;
		for (auto& t : a_m.tris) {
			for (int e = 0; e < 3; ++e) {
				auto a = w.id[t[e]], b = w.id[t[(e + 1) % 3]];
				if (a == b || w.pos[a].x >= kFar || w.pos[b].x >= kFar) {
					continue;
				}
				const auto k = (static_cast<std::uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
				if (seen.insert(k).second) {
					const float len = (w.pos[a] - w.pos[b]).Len();
					w.adj[a].push_back({ b, len });
					w.adj[b].push_back({ a, len });
				}
			}
		}
		return w;
	}

	// Multi-source shortest distance over the mesh surface.
	std::vector<float> SurfaceDistance(const Welded& a_w, const std::vector<std::uint32_t>& a_sources, float a_limit,
		std::vector<std::uint32_t>* a_nearestSource)
	{
		std::vector<float> dist(a_w.pos.size(), std::numeric_limits<float>::infinity());
		if (a_nearestSource) {
			a_nearestSource->assign(a_w.pos.size(), UINT32_MAX);
		}
		using QE = std::pair<float, std::uint32_t>;
		std::priority_queue<QE, std::vector<QE>, std::greater<>> q;
		for (auto s : a_sources) {
			dist[s] = 0;
			if (a_nearestSource) {
				(*a_nearestSource)[s] = s;
			}
			q.push({ 0.0f, s });
		}
		while (!q.empty()) {
			auto [d, v] = q.top();
			q.pop();
			if (d > dist[v] || d > a_limit) {
				continue;
			}
			for (auto& [n, len] : a_w.adj[v]) {
				const float nd = d + len;
				if (nd < dist[n] && nd <= a_limit) {
					dist[n] = nd;
					if (a_nearestSource) {
						(*a_nearestSource)[n] = (*a_nearestSource)[v];
					}
					q.push({ nd, n });
				}
			}
		}
		return dist;
	}
}
