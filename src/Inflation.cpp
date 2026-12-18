// Push out: moves a piece out of the body where it dips into or touches it.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	namespace
	{
		// The nearest point q of a body triangle lies on an open edge (rim of a partial body piece,
		// such as a thigh-only shape) and p sits beside that rim rather than over or under the
		// surface: measuring "above / below" along the triangle's normal is meaningless there.
		bool SideOnOpenRim(const Vec& p, const Vec& q, const Vec& n, const Vec& a, const Vec& b, const Vec& c, const RefData& a_rd,
			std::uint32_t a_tri, float a_d2)
		{
			const std::uint8_t open = a_tri < a_rd.openEdges.size() ? a_rd.openEdges[a_tri] : 0;
			if (!open || a_d2 < 1e-6f) {
				return false;
			}
			// barycentric weights of q: a weight near 0 puts q on the opposite edge
			const Vec   v0 = b - a, v1 = c - a, v2 = q - a;
			const float d00 = v0.Dot(v0), d01 = v0.Dot(v1), d11 = v1.Dot(v1), d20 = v2.Dot(v0), d21 = v2.Dot(v1);
			const float den = d00 * d11 - d01 * d01;
			if (std::fabs(den) < 1e-12f) {
				return false;
			}
			const float wb = (d11 * d20 - d01 * d21) / den, wc = (d00 * d21 - d01 * d20) / den, wa = 1.0f - wb - wc;
			constexpr float kEdge = 0.02f;
			const bool      onOpen = ((open & 1) && wc < kEdge) ||  // edge a-b
			                    ((open & 2) && wa < kEdge) ||       // edge b-c
			                    ((open & 4) && wb < kEdge);         // edge c-a
			if (!onOpen) {
				return false;
			}
			const float dist = std::sqrt(a_d2);
			return std::fabs((p - q).Dot(n)) < 0.7f * dist;  // more than ~45 degrees off the normal
		}
	}

	RefData BuildRefData(const Mesh& a_ref)
	{
		RefData d;
		d.triOrient.assign(a_ref.tris.size(), 1.0f);
		d.vnormal.assign(a_ref.world.size(), Vec{});
		auto w = Weld(a_ref);
		// connected components over welded vertices
		std::vector<std::uint32_t> parent(w.pos.size());
		for (std::uint32_t i = 0; i < parent.size(); ++i) {
			parent[i] = i;
		}
		auto find = [&](std::uint32_t x) {
			while (parent[x] != x) {
				parent[x] = parent[parent[x]];
				x = parent[x];
			}
			return x;
		};
		for (auto& t : a_ref.tris) {
			if (!TriUsable(a_ref, t)) {
				continue;
			}
			const auto a = find(w.id[t[0]]);
			for (int k = 1; k < 3; ++k) {
				const auto b = find(w.id[t[k]]);
				if (a != b) {
					parent[b] = a;
				}
			}
		}
		std::unordered_map<std::uint32_t, std::pair<Vec, std::uint32_t>> centre;  // root -> sum, count
		for (std::uint32_t i = 0; i < w.pos.size(); ++i) {
			if (w.pos[i].x >= kFar) {
				continue;
			}
			auto& c = centre[find(i)];
			c.first += w.pos[i];
			++c.second;
		}
		std::unordered_map<std::uint32_t, double> vol;
		for (auto& t : a_ref.tris) {
			if (!TriUsable(a_ref, t)) {
				continue;
			}
			const auto  root = find(w.id[t[0]]);
			const auto& c = centre[root];
			const Vec   o = c.first * (1.0f / std::max<std::uint32_t>(c.second, 1));
			const Vec   a = a_ref.world[t[0]] - o, b = a_ref.world[t[1]] - o, cc = a_ref.world[t[2]] - o;
			vol[root] += a.Dot(b.Cross(cc));
		}
		for (std::uint32_t ti = 0; ti < a_ref.tris.size(); ++ti) {
			const auto& t = a_ref.tris[ti];
			if (!TriUsable(a_ref, t)) {
				continue;
			}
			d.triOrient[ti] = vol[find(w.id[t[0]])] < 0.0 ? -1.0f : 1.0f;
			const Vec n = (a_ref.world[t[1]] - a_ref.world[t[0]]).Cross(a_ref.world[t[2]] - a_ref.world[t[0]]) * d.triOrient[ti];
			for (auto v : t) {
				d.vnormal[v] += n;
			}
		}
		for (auto& n : d.vnormal) {
			n = n.Norm();
		}
		// open edges (rims of partial body pieces)
		d.openEdges.assign(a_ref.tris.size(), 0);
		{
			std::unordered_map<std::uint64_t, std::uint32_t> uses;
			auto key = [&](std::uint32_t a, std::uint32_t b) { return (static_cast<std::uint64_t>(std::min(a, b)) << 32) | std::max(a, b); };
			for (auto& t : a_ref.tris) {
				if (!TriUsable(a_ref, t)) {
					continue;
				}
				for (int e = 0; e < 3; ++e) {
					const auto a = w.id[t[e]], b = w.id[t[(e + 1) % 3]];
					if (a != b) {
						++uses[key(a, b)];
					}
				}
			}
			for (std::uint32_t ti = 0; ti < a_ref.tris.size(); ++ti) {
				const auto& t = a_ref.tris[ti];
				if (!TriUsable(a_ref, t)) {
					continue;
				}
				for (int e = 0; e < 3; ++e) {
					const auto a = w.id[t[e]], b = w.id[t[(e + 1) % 3]];
					if (a != b && uses[key(a, b)] == 1) {
						d.openEdges[ti] |= static_cast<std::uint8_t>(1u << e);
					}
				}
			}
		}
		return d;
	}

	std::uint32_t AddHolePatches(std::vector<Mesh>& a_meshes, std::vector<std::uint32_t>& a_refs, const std::vector<std::uint32_t>& a_fillers)
	{
		if (a_fillers.empty()) {
			return 0;
		}
		// points of the shapes that fill openings
		constexpr float kNear = 1.0f;  // an opening edge point this close to a filler point counts
		Grid            fill(kNear);
		std::size_t     fillCount = 0;
		for (auto fi : a_fillers) {
			const auto& fm = a_meshes[fi];
			for (std::uint32_t i = 0; i < fm.world.size(); ++i) {
				if (fm.world[i].x < kFar) {
					fill.Add(fm.world[i], fm.world[i], { fi, i });
					++fillCount;
				}
			}
		}
		if (fillCount == 0) {
			return 0;
		}
		auto nearFiller = [&](const Vec& p) {
			bool hit = false;
			fill.Query(p - Vec{ kNear, kNear, kNear }, p + Vec{ kNear, kNear, kNear }, [&](const TriRef& r) {
				if (!hit) {
					const Vec& q = a_meshes[r.mesh].world[r.tri];
					hit = (q - p).Dot(q - p) <= kNear * kNear;
				}
			});
			return hit;
		};

		std::vector<Mesh> lids;
		const auto        bodies = a_refs;
		for (auto r : bodies) {
			const auto& m = a_meshes[r];
			if (m.patchOf >= 0 || (m.role != Role::kCullBody && m.role != Role::kReference)) {
				continue;
			}
			const auto w = Weld(m);
			std::vector<std::uint32_t> orig(w.pos.size(), UINT32_MAX);  // welded -> first mesh vertex
			for (std::uint32_t i = 0; i < m.world.size(); ++i) {
				if (orig[w.id[i]] == UINT32_MAX) {
					orig[w.id[i]] = i;
				}
			}
			// edges used by one triangle only: the edges of openings, in the triangle's winding
			std::unordered_map<std::uint64_t, std::uint32_t> uses;
			for (auto& t : m.tris) {
				if (!TriUsable(m, t)) {
					continue;
				}
				for (int e = 0; e < 3; ++e) {
					const auto a = w.id[t[e]], b = w.id[t[(e + 1) % 3]];
					if (a != b) {
						++uses[(static_cast<std::uint64_t>(std::min(a, b)) << 32) | std::max(a, b)];
					}
				}
			}
			struct Edge
			{
				std::uint32_t to;
				std::uint32_t tri;
				std::uint8_t  bit;
				bool          used;
			};
			std::unordered_map<std::uint32_t, std::vector<Edge>> next;
			std::size_t                                          edges = 0;
			for (std::uint32_t ti = 0; ti < m.tris.size(); ++ti) {
				const auto& t = m.tris[ti];
				if (!TriUsable(m, t)) {
					continue;
				}
				for (int e = 0; e < 3; ++e) {
					const auto a = w.id[t[e]], b = w.id[t[(e + 1) % 3]];
					if (a != b && uses[(static_cast<std::uint64_t>(std::min(a, b)) << 32) | std::max(a, b)] == 1) {
						next[a].push_back({ b, ti, static_cast<std::uint8_t>(1u << e), false });
						++edges;
					}
				}
			}
			if (edges == 0) {
				continue;  // closed body
			}
			// walk the edges into loops; only openings next to a filler shape are closed
			for (auto& [start, list] : next) {
				for (auto& first : list) {
					if (first.used) {
						continue;
					}
					std::vector<std::uint32_t> loop{ start };
					const std::uint32_t        edgeTri = first.tri;
					std::vector<std::pair<std::uint32_t, std::uint8_t>> rim{ { first.tri, first.bit } };
					first.used = true;
					std::uint32_t cur = first.to;
					bool          closed = false;
					while (loop.size() < 2000) {
						if (cur == start) {
							closed = true;
							break;
						}
						loop.push_back(cur);
						auto it = next.find(cur);
						Edge* step = nullptr;
						if (it != next.end()) {
							for (auto& e : it->second) {
								if (!e.used) {
									step = &e;
									break;
								}
							}
						}
						if (!step) {
							break;
						}
						step->used = true;
						rim.push_back({ step->tri, step->bit });
						cur = step->to;
					}
					if (!closed || loop.size() < 3 || loop.size() > 1500) {
						continue;
					}
					std::size_t close = 0;
					Vec         centre;
					for (auto v : loop) {
						close += nearFiller(w.pos[v]) ? 1 : 0;
						centre += w.pos[v];
					}
					if (close * 10 < loop.size() * 6) {
						continue;  // an opening of the body itself (neck, wrists, ...): left open
					}
					centre = centre * (1.0f / static_cast<float>(loop.size()));
					Mesh lid;
					lid.name = std::format("{} (opening lid)", m.name);
					lid.role = Role::kReference;
					lid.patchOf = static_cast<std::int32_t>(r);
					lid.patchTri = edgeTri;
					lid.patchRim = std::move(rim);
					const auto n = static_cast<std::uint32_t>(loop.size());
					lid.world.reserve(n + 1);
					lid.bones.reserve(n + 1);
					static const std::array<const char*, 4> none{ nullptr, nullptr, nullptr, nullptr };
					for (auto v : loop) {
						lid.world.push_back(w.pos[v]);
						const auto o = orig[v];
						lid.bones.push_back(o < m.bones.size() ? m.bones[o] : none);
					}
					lid.world.push_back(centre);
					lid.bones.push_back(lid.bones.front());
					// the edge runs a -> b in the body triangle, so b -> a keeps the winding consistent
					for (std::uint32_t i = 0; i < n; ++i) {
						lid.tris.push_back({ (i + 1) % n, i, n });
					}
					lids.push_back(std::move(lid));
				}
			}
		}
		const auto count = static_cast<std::uint32_t>(lids.size());
		for (auto& lid : lids) {
			if (!t_quiet) {
				logger::info("  '{}': opening of {} edges closed for pushing", lid.name, lid.tris.size());
			}
			a_refs.push_back(static_cast<std::uint32_t>(a_meshes.size()));
			a_meshes.push_back(std::move(lid));
		}
		return count;
	}

	void FinishPatchRefData(const std::vector<Mesh>& a_meshes, std::vector<RefData>& a_refData)
	{
		for (std::uint32_t i = 0; i < a_meshes.size() && i < a_refData.size(); ++i) {
			const auto& lid = a_meshes[i];
			if (lid.patchOf < 0 || static_cast<std::size_t>(lid.patchOf) >= a_refData.size()) {
				continue;
			}
			const auto& body = a_refData[static_cast<std::size_t>(lid.patchOf)];
			const float s = lid.patchTri < body.triOrient.size() ? body.triOrient[lid.patchTri] : 1.0f;
			auto&       d = a_refData[i];
			d.triOrient.assign(lid.tris.size(), s);
			d.vnormal.assign(lid.world.size(), Vec{});
			for (auto& t : lid.tris) {
				const Vec nrm = (lid.world[t[1]] - lid.world[t[0]]).Cross(lid.world[t[2]] - lid.world[t[0]]) * s;
				for (auto v : t) {
					d.vnormal[v] += nrm;
				}
			}
			for (auto& nrm : d.vnormal) {
				nrm = nrm.Norm();
			}
			// the lid and the opening's edge are joined: neither counts as an open rim
			d.openEdges.assign(lid.tris.size(), 0);
			auto& bodyOpen = a_refData[static_cast<std::size_t>(lid.patchOf)].openEdges;
			for (auto& [tri, bit] : lid.patchRim) {
				if (tri < bodyOpen.size()) {
					bodyOpen[tri] &= static_cast<std::uint8_t>(~bit);
				}
			}
		}
	}

	void ComputeInflate(std::vector<Mesh>& a_meshes, std::uint32_t a_piece, const std::vector<std::uint32_t>& a_refs, const Settings& a_cfg,
		const std::vector<RefData>& a_refData)
	{
		auto& m = a_meshes[a_piece];
		m.disp.assign(m.world.size(), Vec{});
		if (a_refs.empty()) {
			return;
		}
		const float        search = a_cfg.inflateSearch;
		Grid               grid(CellSize(a_meshes, a_refs, search));
		for (auto r : a_refs) {
			AddMeshToGrid(grid, a_meshes, r);
		}

		auto                       w = Weld(m);
		std::vector<Vec>           push(w.pos.size());
		std::vector<Vec>           nearN(w.pos.size());  // body surface direction near each vertex

		// Bones of each welded piece vertex: only body parts weighted to the same bones count, so an
		// arm piece is never pushed away from the chest it rests against.
		std::vector<std::array<const char*, 4>> wb(w.pos.size(), { nullptr, nullptr, nullptr, nullptr });
		for (std::uint32_t i = 0; i < m.world.size() && i < m.bones.size(); ++i) {
			auto& dst = wb[w.id[i]];
			for (auto b : m.bones[i]) {
				if (!b) {
					continue;
				}
				for (auto& d : dst) {
					if (d == b) {
						break;
					}
					if (!d) {
						d = b;
						break;
					}
				}
			}
		}
		// Hands and feet: vertices whose strongest bone is a hand, finger, foot or toe bone use
		// their own (usually much smaller) limits, so rings and finger/toe parts stay in shape.
		std::vector<std::uint8_t> ext(w.pos.size(), 0);
		if (a_cfg.handsFeetSeparate) {
			std::unordered_map<const char*, bool> isExt;
			for (std::uint32_t i = 0; i < m.world.size() && i < m.bones.size(); ++i) {
				const char* b = m.bones[i][0];
				if (!b) {
					continue;
				}
				auto [it, inserted] = isExt.try_emplace(b, false);
				if (inserted) {
					std::string n(b);
					std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					for (auto t : { "hand", "finger", "thumb", "foot", "toe" }) {
						if (n.find(t) != std::string::npos) {
							it->second = true;
							break;
						}
					}
				}
				if (it->second) {
					ext[w.id[i]] = 1;
				}
			}
		}
		auto clr = [&](std::uint32_t v) { return ext[v] ? a_cfg.hfClearance : a_cfg.clearance; };
		auto mpush = [&](std::uint32_t v) { return ext[v] ? a_cfg.hfMaxPush : a_cfg.maxPush; };
		auto mdepth = [&](std::uint32_t v) { return ext[v] ? a_cfg.hfMaxDepth : a_cfg.maxDepth; };
		std::uint32_t extCount = 0;
		for (auto e : ext) {
			extCount += e;
		}

		auto shares = [&](const std::array<const char*, 4>& a_piece, const std::array<const char*, 4>& a_body) {
			if (!a_cfg.matchBones || !a_piece[0] || !a_body[0]) {
				return true;
			}
			for (auto x : a_piece) {
				for (auto y : a_body) {
					if (x && x == y) {
						return true;
					}
				}
			}
			return false;
		};
		auto bodyBones = [&](std::uint32_t a_mesh, std::uint32_t a_v) -> const std::array<const char*, 4>& {
			static const std::array<const char*, 4> none{ nullptr, nullptr, nullptr, nullptr };
			const auto& b = a_meshes[a_mesh].bones;
			return a_v < b.size() ? b[a_v] : none;
		};
		std::uint32_t sideOn = 0;  // matches beside the rim of a partial body piece, ignored
		for (std::uint32_t v = 0; v < w.pos.size(); ++v) {
			const Vec& p = w.pos[v];
			if (p.x >= kFar) {
				continue;
			}
			bool  rimSkip = false;
			float bestD2 = search * search;
			Vec   bestQ, bestN;
			bool  found = false;
			grid.Query(p - Vec{ search, search, search }, p + Vec{ search, search, search }, [&](const TriRef& r) {
				const auto& rm = a_meshes[r.mesh];
				const auto& t = rm.tris[r.tri];
				const Vec&  a = rm.world[t[0]];
				const Vec&  b = rm.world[t[1]];
				const Vec&  c = rm.world[t[2]];
				const Vec   q = ClosestOnTri(p, a, b, c);
				const float d2 = (p - q).Dot(p - q);
				if (d2 < bestD2 && (shares(wb[v], bodyBones(r.mesh, t[0])) || shares(wb[v], bodyBones(r.mesh, t[1])) ||
									   shares(wb[v], bodyBones(r.mesh, t[2])))) {
					const Vec n = (b - a).Cross(c - a).Norm() * a_refData[r.mesh].triOrient[r.tri];
					if (n.Dot(n) > 0.0f && SideOnOpenRim(p, q, n, a, b, c, a_refData[r.mesh], r.tri, d2)) {
						rimSkip = true;
						return;  // beside the rim of a partial body piece, not over or under it
					}
					if (n.Dot(n) > 0.0f) {
						bestD2 = d2;
						bestQ = q;
						bestN = n;
						found = true;
					}
				}
			});
			if (rimSkip) {
				++sideOn;
			}
			if (!found) {
				continue;
			}
			nearN[v] = bestN;
			const float s = (p - bestQ).Dot(bestN);  // height above the body surface
			if (s >= clr(v) || s < -mdepth(v)) {
				continue;  // clear already, or deeper than real clipping gets
			}
			const float need = std::min(clr(v) - s, mpush(v));
			if (need > 0.0f) {
				push[v] = bestN * need;
			}
		}

		// Face pass: the piece is usually coarser than the body, so body points can poke through
		// the middle of a piece triangle even when its corners are clear. Lift such triangles.
		std::vector<std::array<std::uint32_t, 3>> wt;
		for (auto& t : m.tris) {
			std::array<std::uint32_t, 3> x{ w.id[t[0]], w.id[t[1]], w.id[t[2]] };
			if (x[0] == x[1] || x[1] == x[2] || x[0] == x[2] || w.pos[x[0]].x >= kFar || w.pos[x[1]].x >= kFar || w.pos[x[2]].x >= kFar) {
				continue;
			}
			wt.push_back(x);
		}
		Grid pts(CellSize(a_meshes, a_refs, search));
		for (auto r : a_refs) {
			const auto& ref = a_meshes[r];
			for (std::uint32_t i = 0; i < ref.world.size(); ++i) {
				if (ref.world[i].x < kFar) {
					pts.Add(ref.world[i], ref.world[i], { r, i });
				}
			}
		}
		std::uint32_t liftedTris = 0;
		for (int pass = 0; pass < 3; ++pass) {
			std::vector<float> lift(w.pos.size(), 0.0f);
			std::vector<Vec>   dir(w.pos.size());
			std::uint32_t      lifted = 0;
			for (auto& t : wt) {
				const Vec A = w.pos[t[0]] + push[t[0]], B = w.pos[t[1]] + push[t[1]], C = w.pos[t[2]] + push[t[2]];
				Vec       n = (B - A).Cross(C - A);
				const float area2 = n.Len();
				if (area2 < 1e-8f) {
					continue;
				}
				n = n * (1.0f / area2);
				const Vec ref = nearN[t[0]] + nearN[t[1]] + nearN[t[2]];
				if (ref.Dot(ref) == 0.0f) {
					continue;  // not near the body
				}
				if (n.Dot(ref) < 0.0f) {
					n = n * -1.0f;  // outward, away from the body
				}
				const bool  tExt = ext[t[0]] || ext[t[1]] || ext[t[2]];
				const float tClr = tExt ? a_cfg.hfClearance : a_cfg.clearance;
				const float tDepth = tExt ? a_cfg.hfMaxDepth : a_cfg.maxDepth;
				const float reach = (tExt ? a_cfg.hfMaxPush : a_cfg.maxPush) + tClr;
				Vec         mn{ std::min({ A.x, B.x, C.x }) - reach, std::min({ A.y, B.y, C.y }) - reach, std::min({ A.z, B.z, C.z }) - reach };
				Vec         mx{ std::max({ A.x, B.x, C.x }) + reach, std::max({ A.y, B.y, C.y }) + reach, std::max({ A.z, B.z, C.z }) + reach };
				const Vec   e0 = B - A, e1 = C - A;
				const float d00 = e0.Dot(e0), d01 = e0.Dot(e1), d11 = e1.Dot(e1);
				const float den = d00 * d11 - d01 * d01;
				if (std::fabs(den) < 1e-12f) {
					continue;
				}
				float worst = -std::numeric_limits<float>::infinity();
				pts.Query(mn, mx, [&](const TriRef& r) {
					const Vec&  b = a_meshes[r.mesh].world[r.tri];
					const float h = (b - A).Dot(n);  // body point height above the triangle
					if (h <= -tClr || h > reach || h > tDepth || h <= worst) {
						return;
					}
					// it pokes through only if that body surface faces the same way as the piece
					if (a_refData[r.mesh].vnormal[r.tri].Dot(n) < 0.5f) {
						return;
					}
					const auto& bb = bodyBones(r.mesh, r.tri);
					if (!shares(wb[t[0]], bb) && !shares(wb[t[1]], bb) && !shares(wb[t[2]], bb)) {
						return;
					}
					const Vec   q = b - n * h - A;  // projected onto the triangle plane
					const float d20 = q.Dot(e0), d21 = q.Dot(e1);
					const float v = (d11 * d20 - d01 * d21) / den;
					const float u = (d00 * d21 - d01 * d20) / den;
					if (v >= -0.02f && u >= -0.02f && u + v <= 1.04f) {
						worst = h;
					}
				});
				if (worst == -std::numeric_limits<float>::infinity()) {
					continue;
				}
				const float need = worst + tClr;
				if (need <= 0.001f) {
					continue;
				}
				++lifted;
				for (auto v : t) {
					lift[v] = std::max(lift[v], need);
					dir[v] += n;
				}
			}
			if (lifted == 0) {
				break;
			}
			liftedTris = std::max(liftedTris, lifted);
			for (std::uint32_t v = 0; v < w.pos.size(); ++v) {
				if (lift[v] > 0.0f) {
					push[v] += dir[v].Norm() * lift[v];
				}
			}
		}

		std::vector<std::uint32_t> sources;
		std::uint32_t              capped = 0, spikes = 0;
		float                      maxLen = 0.0f;
		double                     sumLen = 0.0;
		const std::vector<Vec>     rawPush = push;
		for (std::uint32_t v = 0; v < w.pos.size(); ++v) {
			float len = push[v].Len();
			if (len <= 1e-5f) {
				continue;
			}
			if (len > mpush(v)) {
				// a single point needing more than the maximum while its neighbours need far less is a
				// misreading (usually next to an opening or rim): it takes its neighbours' push instead
				// of being held out at the maximum
				Vec   acc;
				float accLen = 0.0f;
				int   cnt = 0;
				for (auto& [nb, el] : w.adj[v]) {
					const float l = rawPush[nb].Len();
					if (l > 1e-5f && l <= mpush(nb)) {
						acc += rawPush[nb];
						accLen += l;
						++cnt;
					}
				}
				if (cnt >= 2 && accLen / cnt < 0.5f * mpush(v)) {
					push[v] = acc * (1.0f / static_cast<float>(cnt));
					len = push[v].Len();
					++spikes;
				} else {
					push[v] = push[v] * (mpush(v) / len);
					len = mpush(v);
					++capped;
				}
			}
			if (len <= 1e-5f) {
				continue;
			}
			maxLen = std::max(maxLen, len);
			sumLen += len;
			sources.push_back(v);
		}
		if (sources.empty()) {
			return;
		}
		if (!t_quiet)
		logger::info("  '{}': {} points pushed, average {:.2f}, largest {:.2f}{}, {} faces lifted over body points{}{}{}", m.name, sources.size(),
			sumLen / sources.size(), maxLen, capped ? std::format(" ({} held at the maximum push)", capped) : "", liftedTris,
			extCount ? std::format(", {} hand/foot points with their own limits", extCount) : "",
			sideOn ? std::format(", {} matches beside the rim of a partial body piece ignored", sideOn) : "",
			spikes ? std::format(", {} isolated spikes given their neighbours' push", spikes) : "");
		// Tight areas (the crotch, where the piece wraps between the legs, and similar folds):
		// neighbouring points are pushed in clearly different directions there, which crumples the
		// piece. There the result is replaced by a smooth push field: repeated neighbour averaging,
		// with every pushed point held to at least its own need along its own push direction, so
		// the area lifts off as one even layer. Fades into the normal result around it.
		std::vector<float> tight;  // blend toward the smooth field, per welded vertex
		std::vector<Vec>   smooth;
		std::uint32_t      tightCount = 0;
		{
			constexpr float kCosTight = 0.82f;  // about 35 degrees between neighbouring push directions
			constexpr float kReach = 3.0f;      // fade-out distance around tight points
			const std::size_t nw = w.pos.size();
			std::vector<std::uint32_t> seeds;
			std::vector<std::uint8_t>  isSeed(nw, 0);
			for (auto v : sources) {
				const Vec a = push[v].Norm();
				for (auto& [nb, len] : w.adj[v]) {
					if (push[nb].Dot(push[nb]) <= 1e-10f) {
						continue;
					}
					if (a.Dot(push[nb].Norm()) < kCosTight) {
						for (auto x : { v, nb }) {
							if (!isSeed[x]) {
								isSeed[x] = 1;
								seeds.push_back(x);
							}
						}
					}
				}
			}
			if (!seeds.empty()) {
				const auto d = SurfaceDistance(w, seeds, kReach);
				tight.assign(nw, 0.0f);
				std::vector<std::uint32_t> area;
				for (std::uint32_t v = 0; v < nw; ++v) {
					if (d[v] <= kReach) {
						tight[v] = 1.0f - d[v] / kReach;
						area.push_back(v);
					}
				}
				tightCount = static_cast<std::uint32_t>(seeds.size());
				smooth = push;  // points outside the area stay fixed (their push, or nothing)
				std::vector<Vec> next(nw);
				for (int it = 0; it < 48; ++it) {
					for (auto v : area) {
						Vec acc = smooth[v];
						int cnt = 1;
						for (auto& [nb, len] : w.adj[v]) {
							acc += smooth[nb];
							++cnt;
						}
						next[v] = acc * (1.0f / static_cast<float>(cnt));
					}
					for (auto v : area) {
						Vec s2 = next[v];
						const float need = push[v].Len();
						if (need > 1e-5f) {
							const Vec   n = push[v] * (1.0f / need);
							const float along = s2.Dot(n);
							if (along < need) {
								s2 += n * (need - along);  // still clears the body
							}
						}
						const float len = s2.Len();
						if (len > mpush(v)) {
							s2 = s2 * (mpush(v) / len);
						}
						smooth[v] = s2;
					}
				}
			}
		}
		auto finishTight = [&](std::vector<Vec>& a_wdisp) {
			if (tight.empty()) {
				return;
			}
			for (std::uint32_t v = 0; v < a_wdisp.size(); ++v) {
				if (tight[v] <= 0.0f) {
					continue;
				}
				Vec r = a_wdisp[v] * (1.0f - tight[v]) + smooth[v] * tight[v];
				const float need = push[v].Len();
				if (need > 1e-5f) {
					const Vec   n = push[v] * (1.0f / need);
					const float along = r.Dot(n);
					if (along < need) {
						r += n * (need - along);
					}
				}
				const float len = r.Len();
				if (len > mpush(v)) {
					r = r * (mpush(v) / len);
				}
				a_wdisp[v] = r;
			}
			if (!t_quiet) {
				logger::info("  '{}': {} points in tight areas (crotch and similar folds) pushed as one smooth layer", m.name, tightCount);
			}
		};

		// Layers of the same piece stacked close over each other (a folded or doubled gusset, hems,
		// folds): pushed one by one, the inner layer can end up outside the outer one and show its
		// back face. Each outer point is kept outside the point under it, by at least half their
		// original gap, and the correction fades out over the outer layer around it.
		auto keepLayers = [&](std::vector<Vec>& a_wdisp) {
			const std::size_t nw = w.pos.size();
			constexpr float   kCell = 0.8f, kLateral = 0.25f, kMaxGap = 0.8f;
			Grid              g(kCell);
			for (std::uint32_t v = 0; v < nw; ++v) {
				if (w.pos[v].x < kFar) {
					g.Add(w.pos[v], w.pos[v], { 0, v });
				}
			}
			auto near3 = [&](std::uint32_t a, std::uint32_t b) {  // within three edges of each other
				std::vector<std::uint32_t> fr{ a }, seen{ a };
				for (int k = 0; k < 3; ++k) {
					std::vector<std::uint32_t> nx;
					for (auto x : fr) {
						for (auto& [y, len] : w.adj[x]) {
							if (y == b) {
								return true;
							}
							if (std::find(seen.begin(), seen.end(), y) == seen.end()) {
								seen.push_back(y);
								nx.push_back(y);
							}
						}
					}
					fr.swap(nx);
				}
				return false;
			};
			struct Pair
			{
				std::uint32_t inner, outer;
				Vec           n;
				float         gap;
			};
			// the piece's own surface direction at each point
			std::vector<Vec> pn(nw);
			for (auto& t : m.tris) {
				if (!TriUsable(m, t)) {
					continue;
				}
				const Vec fn = (m.world[t[1]] - m.world[t[0]]).Cross(m.world[t[2]] - m.world[t[0]]);
				for (auto v : t) {
					pn[w.id[v]] += fn;
				}
			}
			for (auto& x : pn) {
				x = x.Norm();
			}
			std::vector<Pair> pairs;
			for (std::uint32_t v = 0; v < nw; ++v) {
				if (nearN[v].Dot(nearN[v]) == 0.0f || w.pos[v].x >= kFar) {
					continue;  // not near the body
				}
				const Vec n = nearN[v].Norm();
				const Vec& p = w.pos[v];
				g.Query(p - Vec{ kMaxGap, kMaxGap, kMaxGap }, p + Vec{ kMaxGap, kMaxGap, kMaxGap }, [&](const TriRef& r) {
					const auto u = r.tri;
					if (u == v) {
						return;
					}
					const Vec   d = w.pos[u] - p;
					const float h = d.Dot(n);
					if (h <= 0.02f || h > kMaxGap) {
						return;
					}
					const float lat2 = d.Dot(d) - h * h;
					if (lat2 > kLateral * kLateral) {
						return;
					}
					// real layers lie over the same stretch of body and run parallel to each other;
					// the two sides of a strip pressed into a crease (between the buttocks, the inner
					// thighs) face each other instead and are left alone
					if (nearN[u].Dot(nearN[u]) == 0.0f || nearN[u].Norm().Dot(n) < 0.3f) {
						return;  // the two sides of a crease lie over opposite body surfaces
					}
					if (std::fabs(pn[u].Dot(pn[v])) < 0.5f) {
						return;
					}
					if (push[v].Dot(push[v]) == 0.0f && push[u].Dot(push[u]) == 0.0f) {
						return;  // neither was pushed: nothing to keep in order
					}
					if (near3(v, u)) {
						return;
					}
					pairs.push_back({ v, u, n, h });
				});
			}
			if (pairs.empty()) {
				return;
			}
			std::vector<std::uint8_t> isInner(nw, 0);
			for (auto& pr : pairs) {
				isInner[pr.inner] = 1;
			}
			std::uint32_t kept = 0;
			std::vector<std::uint8_t> moved(nw, 0);
			std::vector<float> added(nw, 0.0f);  // correction a point has taken so far
			for (int it = 0; it < 4; ++it) {
				std::vector<Vec>           corr(nw);
				std::vector<std::uint32_t> src;
				for (auto& pr : pairs) {
					const float now = (w.pos[pr.outer] + a_wdisp[pr.outer] - w.pos[pr.inner] - a_wdisp[pr.inner]).Dot(pr.n);
					const float want = pr.gap * 0.5f;
					// a point never takes more correction in total than the gap of the layer under it,
					// so pairs cannot keep pushing each other further out
					const float room = pr.gap - added[pr.outer];
					if (now < want && room > 0.0f) {
						const Vec c = pr.n * std::min(want - now, room);
						if (c.Dot(c) > corr[pr.outer].Dot(corr[pr.outer])) {
							if (corr[pr.outer].Dot(corr[pr.outer]) == 0.0f) {
								src.push_back(pr.outer);
							}
							corr[pr.outer] = c;
						}
					}
				}
				if (src.empty()) {
					break;
				}
				// fade the correction out over the outer layer, never onto the layer underneath
				std::vector<std::uint32_t> nearest;
				const float                R = std::max(a_cfg.smoothRadius, 0.5f);
				const auto                 dist = SurfaceDistance(w, src, R, &nearest);
				for (std::uint32_t v = 0; v < nw; ++v) {
					if (dist[v] > R || nearest[v] == UINT32_MAX || (isInner[v] && corr[v].Dot(corr[v]) == 0.0f)) {
						continue;
					}
					const float f = 1.0f - dist[v] / R;
					added[v] += corr[nearest[v]].Len() * f;
					Vec r2 = a_wdisp[v] + corr[nearest[v]] * f;
					const float len = r2.Len();
					if (len > mpush(v)) {
						r2 = r2 * (mpush(v) / len);
					}
					a_wdisp[v] = r2;
					if (!moved[v] && corr[v].Dot(corr[v]) > 0.0f) {
						moved[v] = 1;
						++kept;
					}
				}
			}
			if (kept && !t_quiet) {
				logger::info("  '{}': {} points of stacked layers (folds, doubled parts) kept outside the layer under them", m.name, kept);
			}
		};

		if (a_cfg.pushStyle == 1) {
			// Even push: every vertex moves along the piece's own (smoothed) surface normal, by an
			// amount that spreads out from the pushed points in wide, gentle slopes. No crossing
			// directions and no spikes in tight areas such as the crotch, at the cost of moving a
			// larger area a little.
			const std::size_t nw = w.pos.size();
			std::vector<Vec>  pn(nw);
			for (auto& t : m.tris) {
				if (!TriUsable(m, t)) {
					continue;
				}
				const Vec n = (m.world[t[1]] - m.world[t[0]]).Cross(m.world[t[2]] - m.world[t[0]]);
				for (auto v : t) {
					pn[w.id[v]] += n;
				}
			}
			const float reach = std::max(a_cfg.smoothRadius * 2.0f, 1.0f);
			const float slope = maxLen / reach;
			std::vector<float> mag(nw, 0.0f);
			std::vector<Vec>   ref(nw);  // push direction carried out from the nearest strong point
			using Item = std::pair<float, std::uint32_t>;
			std::priority_queue<Item> pq;
			for (auto v : sources) {
				mag[v] = push[v].Len();
				ref[v] = push[v].Norm();
				pq.push({ mag[v], v });
			}
			while (!pq.empty()) {
				auto [val, v] = pq.top();
				pq.pop();
				if (val < mag[v]) {
					continue;
				}
				for (auto& [nb, len] : w.adj[v]) {
					const float cand = val - slope * len;
					if (cand > mag[nb] && cand > 1e-4f) {
						mag[nb] = cand;
						ref[nb] = ref[v];
						pq.push({ cand, nb });
					}
				}
			}
			// direction: own normal turned to the push side, then smoothed over neighbours
			std::vector<Vec> dirv(nw);
			for (std::size_t v = 0; v < nw; ++v) {
				if (mag[v] <= 0.0f) {
					continue;
				}
				Vec n = pn[v].Norm();
				if (n.Dot(n) == 0.0f) {
					n = ref[v];
				} else if (n.Dot(ref[v]) < 0.0f) {
					n = n * -1.0f;
				}
				dirv[v] = n;
			}
			for (int it = 0; it < 4; ++it) {
				std::vector<Vec>   nd(nw);
				std::vector<float> nm(nw, 0.0f);
				for (std::size_t v = 0; v < nw; ++v) {
					if (mag[v] <= 0.0f) {
						continue;
					}
					Vec   acc = dirv[v];
					float sum = mag[v];
					int   cnt = 1;
					for (auto& [nb, len] : w.adj[v]) {
						if (mag[nb] > 0.0f) {
							acc += dirv[nb];
							sum += mag[nb];
							++cnt;
						}
					}
					nd[v] = acc.Norm();
					nm[v] = std::max(sum / cnt, push[v].Len());  // pushed points keep at least their need
				}
				dirv.swap(nd);
				mag.swap(nm);
			}
			std::vector<Vec> wdisp(nw);
			for (std::size_t v = 0; v < nw; ++v) {
				if (mag[v] <= 0.0f || dirv[v].Dot(dirv[v]) == 0.0f) {
					continue;
				}
				float amount = mag[v];
				if (push[v].Dot(push[v]) > 0.0f) {
					// still clears the body along the new direction
					amount /= std::max(dirv[v].Dot(push[v].Norm()), 0.5f);
				}
				wdisp[v] = dirv[v] * std::min(amount, mpush(static_cast<std::uint32_t>(v)));
			}
			finishTight(wdisp);
			keepLayers(wdisp);
			for (std::uint32_t i = 0; i < m.world.size(); ++i) {
				m.disp[i] = wdisp[w.id[i]];
				if (m.disp[i].Dot(m.disp[i]) > 1e-8f) {
					++m.changed;
				}
			}
			return;
		}

		// Smooth falloff around the pushed areas.
		std::vector<std::uint32_t> nearest;
		const float                R = a_cfg.smoothRadius;
		auto                       dist = SurfaceDistance(w, sources, R, &nearest);
		std::vector<Vec>           wdisp(w.pos.size());
		for (std::uint32_t v = 0; v < w.pos.size(); ++v) {
			if (push[v].Dot(push[v]) > 0.0f) {
				wdisp[v] = push[v];
			} else if (R > 0.0f && dist[v] < R && nearest[v] != UINT32_MAX) {
				wdisp[v] = push[nearest[v]] * (1.0f - dist[v] / R);
				const float len = wdisp[v].Len();
				if (len > mpush(v)) {  // falloff from a torso area never exceeds a hand/foot limit
					wdisp[v] = len > 0.0f ? wdisp[v] * (mpush(v) / len) : Vec{};
				}
			}
		}
		finishTight(wdisp);
		keepLayers(wdisp);
		for (std::uint32_t i = 0; i < m.world.size(); ++i) {
			m.disp[i] = wdisp[w.id[i]];
			if (m.disp[i].Dot(m.disp[i]) > 1e-8f) {
				++m.changed;
			}
		}
	}
}
