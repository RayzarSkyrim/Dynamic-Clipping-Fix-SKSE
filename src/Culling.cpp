// Hide body: finds the body triangles covered by a piece.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	// ---------------------------------------------------------------- culling

	void ComputeCull(std::vector<Mesh>& a_meshes, std::uint32_t a_body, const std::vector<std::uint32_t>& a_covers, const Settings& a_cfg,
		const std::unordered_set<std::uint32_t>* a_keep, std::uint32_t a_keepCount)
	{
		auto& body = a_meshes[a_body];
		body.culled.assign(body.tris.size(), 0);
		if (a_covers.empty()) {
			logger::info("  '{}': no torso piece shapes to hide it with", body.name);
			return;
		}
		const float g = std::max(a_cfg.coverDistance, a_cfg.limbCoverDistance);
		Grid        grid(CellSize(a_meshes, a_covers, g));
		for (auto c : a_covers) {
			AddMeshToGrid(grid, a_meshes, c);
		}

		auto             w = Weld(body);
		std::vector<Vec> normal(w.pos.size());
		for (auto& t : body.tris) {
			if (!TriUsable(body, t)) {
				continue;
			}
			const auto& a = body.world[t[0]];
			const auto& b = body.world[t[1]];
			const auto& c = body.world[t[2]];
			const Vec   n = (b - a).Cross(c - a);  // area weighted
			for (auto v : t) {
				normal[w.id[v]] += n;
			}
		}

		// arms and legs: pieces around them (bracers, pauldrons, boot tops) often stand off the
		// skin with openings you can look into, so they must sit closer to hide it
		std::vector<std::uint8_t> limb(w.pos.size(), 0);
		{
			std::unordered_map<const char*, bool> isLimb;
			for (std::uint32_t i = 0; i < body.world.size() && i < body.bones.size(); ++i) {
				const char* b = body.bones[i][0];
				if (!b) {
					continue;
				}
				auto [it, inserted] = isLimb.try_emplace(b, false);
				if (inserted) {
					std::string n(b);
					std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					for (auto t : { "upperarm", "forearm", "elbow", "hand", "finger", "thumb", "thigh", "calf", "knee", "foot", "toe" }) {
						if (n.find(t) != std::string::npos) {
							it->second = true;
							break;
						}
					}
				}
				if (it->second) {
					limb[w.id[i]] = 1;
				}
			}
		}

		std::vector<std::uint8_t> covered(w.pos.size(), 0);
		std::vector<float>        gap(w.pos.size(), 0.0f);
		std::uint32_t             nCovered = 0;
		float                     maxGap = 0.0f;
		for (std::uint32_t v = 0; v < w.pos.size(); ++v) {
			const Vec  n = normal[v].Norm();
			const Vec& p = w.pos[v];
			if (n.Dot(n) == 0.0f || p.x >= kFar) {
				continue;
			}
			const float lim = limb[v] ? std::min(a_cfg.limbCoverDistance, a_cfg.coverDistance) : a_cfg.coverDistance;
			const float L = a_cfg.coverDistance;  // the slot 32 piece keeps the original rules
			// Both directions, so inverted winding on either mesh still works.
			const Vec p0 = p - n * L, p1 = p + n * L;
			Vec       mn{ std::min(p0.x, p1.x), std::min(p0.y, p1.y), std::min(p0.z, p1.z) };
			Vec       mx{ std::max(p0.x, p1.x), std::max(p0.y, p1.y), std::max(p0.z, p1.z) };
			float     best = kFar;
			grid.Query(mn, mx, [&](const TriRef& r) {
				const auto& m = a_meshes[r.mesh];
				const auto& t = m.tris[r.tri];
				const Vec&  a = m.world[t[0]];
				const Vec&  b = m.world[t[1]];
				const Vec&  c = m.world[t[2]];
				const float h = SegmentHitT(p0, p1, a, b, c);
				if (h < 0.0f) {
					return;
				}
				const float d = std::fabs(h - 0.5f) * 2.0f * L;
				if (m.torsoCover) {
					best = std::min(best, 0.0f);  // original rules: any hit within the cover distance, no gap margin
					return;
				}
				if (d > lim) {
					return;
				}
				// only faces lying over the skin, not rims or edges standing across it
				const Vec fn = (b - a).Cross(c - a).Norm();
				if (std::fabs(fn.Dot(n)) < 0.35f) {
					return;
				}
				best = std::min(best, d);
			});
			if (best < kFar) {
				covered[v] = 1;
				gap[v] = best;
				maxGap = std::max(maxGap, best);
				++nCovered;
			}
		}

		// painted keep-visible masks of the worn pieces: those body points are never hidden
		if (a_keep && !a_keep->empty()) {
			if (a_keepCount == body.vertexCount && body.gidx.size() == body.world.size()) {
				std::uint32_t kept = 0;
				for (std::uint32_t i = 0; i < body.world.size(); ++i) {
					if (a_keep->contains(body.gidx[i]) && covered[w.id[i]]) {
						covered[w.id[i]] = 0;
						++kept;
					}
				}
				if (!t_quiet) {
					logger::info("  '{}': {} body points kept visible by painted masks", body.name, kept);
				}
			} else if (!t_quiet) {
				logger::info("  '{}': painted mask made for a body with {} vertices, this one has {} - not used", body.name, a_keepCount,
					body.vertexCount);
			}
		}

		std::vector<std::uint32_t> uncovered;
		for (std::uint32_t v = 0; v < w.pos.size(); ++v) {
			if (!covered[v]) {
				uncovered.push_back(v);
			}
		}
		// Kept visible near a piece's edges: the margin, plus more where the piece stands further
		// off the skin, since a wider gap lets you see deeper under the edge.
		const float margin = a_cfg.cullMargin;
		auto        dist = SurfaceDistance(w, uncovered, margin + a_cfg.gapMargin * maxGap + 1.0f);
		for (std::uint32_t t = 0; t < body.tris.size(); ++t) {
			bool deep = true;
			for (auto v : body.tris[t]) {
				const auto id = w.id[v];
				if (!covered[id] || dist[id] < margin + a_cfg.gapMargin * gap[id]) {
					deep = false;
					break;
				}
			}
			if (deep) {
				body.culled[t] = 1;
				++body.changed;
			}
		}
		if (!t_quiet) {
			logger::info("  '{}': {} of {} body points covered, {} triangles to hide (grid max {} per cell)", body.name, nCovered, w.pos.size(),
				body.changed, grid.MaxCell());
		}
	}
}
