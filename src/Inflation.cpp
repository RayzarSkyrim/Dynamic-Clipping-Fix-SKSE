// Push out: moves a piece out of the body where it dips into or touches it.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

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
		return d;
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
		for (std::uint32_t v = 0; v < w.pos.size(); ++v) {
			const Vec& p = w.pos[v];
			if (p.x >= kFar) {
				continue;
			}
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
					if (n.Dot(n) > 0.0f) {
						bestD2 = d2;
						bestQ = q;
						bestN = n;
						found = true;
					}
				}
			});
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
		std::uint32_t              capped = 0;
		float                      maxLen = 0.0f;
		double                     sumLen = 0.0;
		for (std::uint32_t v = 0; v < w.pos.size(); ++v) {
			float len = push[v].Len();
			if (len <= 1e-5f) {
				continue;
			}
			if (len > mpush(v)) {
				push[v] = len > 0.0f ? push[v] * (mpush(v) / len) : Vec{};
				len = mpush(v);
				++capped;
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
		logger::info("  '{}': {} points pushed, average {:.2f}, largest {:.2f}{}, {} faces lifted over body points{}", m.name, sources.size(),
			sumLen / sources.size(), maxLen, capped ? std::format(" ({} held at the maximum push)", capped) : "", liftedTris,
			extCount ? std::format(", {} hand/foot points with their own limits", extCount) : "");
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
		for (std::uint32_t i = 0; i < m.world.size(); ++i) {
			m.disp[i] = wdisp[w.id[i]];
			if (m.disp[i].Dot(m.disp[i]) > 1e-8f) {
				++m.changed;
			}
		}
	}
}
