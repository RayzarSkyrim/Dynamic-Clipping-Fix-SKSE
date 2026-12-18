// Bone weight matching: armor vertices near the body take the body's bone weights there.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	std::uint64_t WeightSettingsHash(const Settings& a_cfg)
	{
		std::uint64_t h = HashFloats({ a_cfg.weightDistance, a_cfg.weightFade, a_cfg.weightMaxLost, 3.0f });
		for (char c : a_cfg.dynamicBones) {
			h = HashMix(h, static_cast<std::uint8_t>(std::tolower(static_cast<unsigned char>(c))));
		}
		return h;
	}

	namespace
	{
		struct NodeW
		{
			const void* node;
			float       w;
		};

		void AddTo(std::vector<NodeW>& a_list, const void* a_node, float a_w)
		{
			for (auto& e : a_list) {
				if (e.node == a_node) {
					e.w += a_w;
					return;
				}
			}
			a_list.push_back({ a_node, a_w });
		}

		// Barycentric coordinates of q (a point on triangle abc).
		std::array<float, 3> Barycentric(const Vec& q, const Vec& a, const Vec& b, const Vec& c)
		{
			const Vec   v0 = b - a, v1 = c - a, v2 = q - a;
			const float d00 = v0.Dot(v0), d01 = v0.Dot(v1), d11 = v1.Dot(v1), d20 = v2.Dot(v0), d21 = v2.Dot(v1);
			const float den = d00 * d11 - d01 * d01;
			if (std::fabs(den) < 1e-12f) {
				return { 1.0f / 3, 1.0f / 3, 1.0f / 3 };
			}
			const float v = std::clamp((d11 * d20 - d01 * d21) / den, 0.0f, 1.0f);
			const float w = std::clamp((d00 * d21 - d01 * d20) / den, 0.0f, 1.0f - v);
			return { 1.0f - v - w, v, w };
		}
	}

	void ComputeWeights(std::vector<Mesh>& a_meshes, std::uint32_t a_piece, const std::vector<std::uint32_t>& a_refs, const Settings& a_cfg,
		const std::vector<std::uint32_t>& a_fillers)
	{
		auto& m = a_meshes[a_piece];
		m.weightPatch.reset();
		m.weightChanged = 0;
		if (!m.matchWeights) {
			return;
		}
		if (m.vfmt == 0 || m.origSkin.size() != m.world.size() || m.wgroup.size() != m.world.size()) {
			if (!t_quiet) {
				logger::info("  '{}': bone weights left as they are (the vertex weight format could not be confirmed)", m.name);
			}
			return;
		}
		std::vector<std::uint32_t> refs;
		for (auto r : a_refs) {
			const auto& rm = a_meshes[r];
			if (rm.wts.size() == rm.world.size() && !rm.boneNode.empty()) {
				refs.push_back(r);
			}
		}
		if (refs.empty()) {
			if (!t_quiet) {
				logger::info("  '{}': bone weights left as they are (no body weights could be read)", m.name);
			}
			return;
		}

		// --- crotch body weights: only the pushed crotch area, fading out around it
		std::vector<float> region;
		if (m.matchRegion) {
			region.assign(m.world.size(), 0.0f);
			constexpr float kFillerReach = 4.0f;  // pushed vertices this close to a genital/anus shape
			constexpr float kFade = 3.0f;          // surface distance over which the area fades out
			Grid            fill(kFillerReach);
			for (auto fi : a_fillers) {
				const auto& fm = a_meshes[fi];
				for (std::uint32_t i = 0; i < fm.world.size(); ++i) {
					if (fm.world[i].x < kFar) {
						fill.Add(fm.world[i], fm.world[i], { fi, i });
					}
				}
			}
			std::unordered_map<const char*, std::uint8_t> kind;  // bit 0 genital, 1 left thigh, 2 right thigh
			auto kindOf = [&](const char* a_name) -> std::uint8_t {
				if (!a_name) {
					return 0;
				}
				auto [it, inserted] = kind.try_emplace(a_name, std::uint8_t{ 0 });
				if (inserted) {
					std::string n(a_name);
					std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					for (auto t : { "vagina", "pussy", "clit", "labia", "anus" }) {
						if (n.find(t) != std::string::npos) {
							it->second |= 1;
						}
					}
					if (n.find("l thigh") != std::string::npos) {
						it->second |= 2;
					}
					if (n.find("r thigh") != std::string::npos) {
						it->second |= 4;
					}
				}
				return it->second;
			};
			const auto                 w = Weld(m);
			std::vector<std::uint8_t>  isSrc(w.pos.size(), 0);
			std::vector<std::uint32_t> src;
			for (std::uint32_t mi = 0; mi < m.world.size(); ++mi) {
				if (mi >= m.disp.size() || m.disp[mi].Dot(m.disp[mi]) < 1e-8f || m.world[mi].x >= kFar) {
					continue;  // not pushed
				}
				std::uint8_t k = 0;
				if (mi < m.bones.size()) {
					for (auto b : m.bones[mi]) {
						k |= kindOf(b);
					}
				}
				bool crotch = (k & 1) || (k & 6) == 6;
				if (!crotch) {
					const Vec& p = m.world[mi];
					fill.Query(p - Vec{ kFillerReach, kFillerReach, kFillerReach }, p + Vec{ kFillerReach, kFillerReach, kFillerReach }, [&](const TriRef& r) {
						if (!crotch) {
							const Vec& q = a_meshes[r.mesh].world[r.tri];
							crotch = (q - p).Dot(q - p) <= kFillerReach * kFillerReach;
						}
					});
				}
				if (crotch && !isSrc[w.id[mi]]) {
					isSrc[w.id[mi]] = 1;
					src.push_back(w.id[mi]);
				}
			}
			if (src.empty()) {
				return;  // nothing pushed in the crotch area
			}
			const auto dist = SurfaceDistance(w, src, kFade);
			for (std::uint32_t mi = 0; mi < m.world.size(); ++mi) {
				const float d = dist[w.id[mi]];
				region[mi] = d <= 0.0f ? 1.0f : (d < kFade ? 1.0f - d / kFade : 0.0f);
			}
		}

		const float matchDist = a_cfg.weightDistance;
		const float fade = a_cfg.weightFade;
		const float reach = matchDist + fade;
		const float maxLost = a_cfg.weightMaxLost;
		const auto  dynTokens = SplitNames(a_cfg.dynamicBones);
		std::unordered_map<const char*, bool> dynCache;
		auto isDynamic = [&](const char* a_name) {
			if (!a_name || dynTokens.empty()) {
				return false;
			}
			auto [it, inserted] = dynCache.try_emplace(a_name, false);
			if (inserted) {
				it->second = NameMatches(a_name, dynTokens);
			}
			return it->second;
		};

		// the piece's bones by skeleton node (first skin bone with that node)
		std::unordered_map<const void*, std::uint16_t> armorIdx;
		for (std::uint16_t b = 0; b < m.boneNode.size(); ++b) {
			if (m.boneNode[b]) {
				armorIdx.try_emplace(m.boneNode[b], b);
			}
		}
		// nodes each body shape uses
		std::unordered_map<std::uint32_t, std::unordered_set<const void*>> refNodes;
		for (auto r : refs) {
			auto& set = refNodes[r];
			for (auto n : a_meshes[r].boneNode) {
				if (n) {
					set.insert(n);
				}
			}
		}

		Grid grid(CellSize(a_meshes, refs, reach));
		for (auto r : refs) {
			AddMeshToGrid(grid, a_meshes, r);
		}
		auto shares = [](const std::array<const char*, 4>& a_piece, const std::array<const char*, 4>& a_body) {
			if (!a_piece[0] || !a_body[0]) {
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
		static const std::array<const char*, 4> noBones{ nullptr, nullptr, nullptr, nullptr };
		auto bonesOf = [&](const Mesh& a_mesh, std::uint32_t a_v) -> const std::array<const char*, 4>& {
			return a_v < a_mesh.bones.size() ? a_mesh.bones[a_v] : noBones;
		};

		const std::size_t     groups = m.groupParts.size();
		std::vector<std::int32_t> groupResult(groups, -2);  // -2 not done, -1 unchanged, else index into results
		std::vector<SkinBytes>    results;
		std::uint32_t skFar = 0, skLost = 0, skPhysics = 0, skPalette = 0, same = 0;

		for (std::uint32_t mi = 0; mi < m.world.size(); ++mi) {
			const auto g = m.wgroup[mi];
			if (groupResult[g] != -2) {
				continue;
			}
			groupResult[g] = -1;
			const auto& parts = m.groupParts[g];
			const Vec&  p = m.world[mi];
			if (parts.empty() || p.x >= kFar) {
				continue;  // not drawn
			}
			if (!region.empty() && region[mi] <= 0.0f) {
				groupResult[g] = -2;  // outside the crotch area: another copy of the slot may be inside
				continue;
			}

			// --- the piece's own weights, decoded the way the GPU reads them
			const auto&   sb = m.origSkin[mi];
			std::uint16_t hw[4];
			std::memcpy(hw, sb.data(), sizeof(hw));
			std::pair<std::uint16_t, float> aw[4];
			int                             na = 0;
			float                           aSum = 0.0f;
			for (int k = 0; k < 4; ++k) {
				const float w = HalfToFloat(hw[k]);
				if (!(w > 0.0f && w <= 1.001f)) {
					continue;
				}
				const auto   idx = sb[8 + k];
				std::int32_t b = -1;
				if (m.vfmt == 2) {
					b = idx;
				} else if (idx < m.partBones[parts[0]].size()) {
					b = m.partBones[parts[0]][idx];
				}
				if (b < 0 || b >= static_cast<std::int32_t>(m.boneNode.size())) {
					continue;
				}
				aw[na++] = { static_cast<std::uint16_t>(b), w };
				aSum += w;
			}
			if (na == 0 || aSum <= 0.0f) {
				continue;
			}

			// --- nearest body point among body parts on the same bones
			float         bestD2 = reach * reach;
			Vec           bestQ;
			TriRef        bestT{};
			bool          found = false;
			const auto&   pb = bonesOf(m, mi);
			grid.Query(p - Vec{ reach, reach, reach }, p + Vec{ reach, reach, reach }, [&](const TriRef& r) {
				const auto& rm = a_meshes[r.mesh];
				const auto& t = rm.tris[r.tri];
				const Vec   q = ClosestOnTri(p, rm.world[t[0]], rm.world[t[1]], rm.world[t[2]]);
				const float d2 = (p - q).Dot(p - q);
				if (d2 < bestD2 && (shares(pb, bonesOf(rm, t[0])) || shares(pb, bonesOf(rm, t[1])) || shares(pb, bonesOf(rm, t[2])))) {
					bestD2 = d2;
					bestQ = q;
					bestT = r;
					found = true;
				}
			});
			if (!found) {
				++skFar;
				continue;
			}
			const float d = std::sqrt(bestD2);
			float       f = d <= matchDist ? 1.0f : (fade > 0.0f ? 1.0f - (d - matchDist) / fade : 0.0f);
			if (!region.empty()) {
				f *= region[mi];
			}
			if (f <= 0.0f) {
				++skFar;
				continue;
			}

			// --- the body's weights at that point, by node
			const auto&        rm = a_meshes[bestT.mesh];
			const auto&        t = rm.tris[bestT.tri];
			const auto         bary = Barycentric(bestQ, rm.world[t[0]], rm.world[t[1]], rm.world[t[2]]);
			std::vector<NodeW> body;
			std::vector<const char*> bodyNames;
			for (int k = 0; k < 3; ++k) {
				for (auto& [bi, w] : rm.wts[t[k]]) {
					if (w <= 0.0f || bi >= rm.boneNode.size() || !rm.boneNode[bi]) {
						continue;
					}
					const auto before = body.size();
					AddTo(body, rm.boneNode[bi], w * bary[k]);
					if (body.size() != before) {
						bodyNames.push_back(rm.boneName[bi]);
					}
				}
			}
			float total = 0.0f, lost = 0.0f;
			std::vector<NodeW> target;
			for (std::size_t k = 0; k < body.size(); ++k) {
				total += body[k].w;
				if (isDynamic(bodyNames[k]) || !armorIdx.contains(body[k].node)) {
					lost += body[k].w;  // the piece cannot follow this part of the body's motion
				} else {
					target.push_back(body[k]);
				}
			}
			if (total <= 0.0f || lost / total > maxLost || target.empty()) {
				++skLost;
				continue;
			}
			const float tSum = total - lost;
			for (auto& e : target) {
				e.w /= tSum;
			}

			// --- split the piece's weights: physics / piece-only bones are kept, the rest is matched
			const auto&                          bodySet = refNodes[bestT.mesh];
			std::vector<std::pair<std::uint16_t, float>> keep;
			std::vector<NodeW>                   rest;
			float                                kept = 0.0f;
			for (int k = 0; k < na; ++k) {
				const auto [b, w] = aw[k];
				const void* node = m.boneNode[b];
				if (isDynamic(m.boneName[b]) || !node || !bodySet.contains(node)) {
					keep.push_back({ b, w / aSum });
					kept += w / aSum;
				} else {
					AddTo(rest, node, w / aSum);
				}
			}
			if (kept >= 0.5f) {
				++skPhysics;  // mostly moved by its own (physics) bones: left alone
				continue;
			}
			const float rSum = 1.0f - kept;
			// blend toward the body: full within the match distance, fading out beyond
			std::vector<NodeW> blended;
			for (auto& e : target) {
				AddTo(blended, e.node, e.w * f);
			}
			for (auto& e : rest) {
				AddTo(blended, e.node, (rSum > 0.0f ? e.w / rSum : 0.0f) * (1.0f - f));
			}

			// --- back to the piece's own bone numbers, as the vertex's partitions can address them
			std::vector<std::pair<std::uint16_t, float>> out = keep;  // skin bone, weight
			for (auto& e : blended) {
				if (e.w <= 0.0f) {
					continue;
				}
				const auto b = armorIdx.at(e.node);
				auto       it = std::find_if(out.begin(), out.end(), [&](auto& x) { return x.first == b; });
				if (it != out.end()) {
					it->second += e.w * rSum;
				} else {
					out.push_back({ b, e.w * rSum });
				}
			}
			std::vector<std::pair<std::uint8_t, float>> slots;  // index byte, weight
			float dropped = 0.0f;
			for (auto& [b, w] : out) {
				std::int32_t idx = -1;
				if (m.vfmt == 2) {
					idx = b < 256 ? b : -1;
				} else {
					for (auto pi : parts) {
						const auto& list = m.partBones[pi];
						const auto  it = std::find(list.begin(), list.end(), b);
						const auto  k = it == list.end() ? -1 : static_cast<std::int32_t>(it - list.begin());
						if (k < 0 || k > 255 || (idx >= 0 && k != idx)) {
							idx = -1;
							break;
						}
						idx = k;
					}
				}
				if (idx < 0) {
					dropped += w;
				} else {
					slots.push_back({ static_cast<std::uint8_t>(idx), w });
				}
			}
			if (dropped > maxLost || slots.empty()) {
				++skPalette;
				continue;
			}
			std::sort(slots.begin(), slots.end(), [](auto& x, auto& y) { return x.second > y.second; });
			if (slots.size() > 4) {
				slots.resize(4);
			}
			float sSum = 0.0f;
			for (auto& s : slots) {
				sSum += s.second;
			}
			SkinBytes outBytes{};
			float     diff = 0.0f;
			std::uint16_t ow[4]{};
			for (std::size_t k = 0; k < slots.size(); ++k) {
				ow[k] = FloatToHalf(slots[k].second / sSum);
				outBytes[8 + k] = slots[k].first;
			}
			std::memcpy(outBytes.data(), ow, sizeof(ow));
			// change compared per index byte (same addressing on both sides)
			for (int k = 0; k < 4; ++k) {
				const float nw = HalfToFloat(ow[k]);
				float       old = 0.0f;
				for (int j = 0; j < 4; ++j) {
					const float w = HalfToFloat(hw[j]);
					if (w > 0.0f && w <= 1.001f && sb[8 + j] == outBytes[8 + k]) {
						old += w / aSum;
					}
				}
				if (nw > 0.0f) {
					diff = std::max(diff, std::fabs(nw - old));
				}
			}
			for (int j = 0; j < 4; ++j) {
				const float w = HalfToFloat(hw[j]);
				if (!(w > 0.0f && w <= 1.001f)) {
					continue;
				}
				bool still = false;
				for (std::size_t k = 0; k < slots.size(); ++k) {
					still |= outBytes[8 + k] == sb[8 + j];
				}
				if (!still) {
					diff = std::max(diff, w / aSum);
				}
			}
			if (diff < 0.01f) {
				++same;
				continue;
			}
			groupResult[g] = static_cast<std::int32_t>(results.size());
			results.push_back(outBytes);
		}

		auto patch = std::make_shared<WeightPatch>();
		for (std::uint32_t mi = 0; mi < m.world.size(); ++mi) {
			const auto r = groupResult[m.wgroup[mi]];
			if (r < 0) {
				continue;
			}
			patch->verts.push_back(mi);
			patch->ours.push_back(results[static_cast<std::size_t>(r)]);
			patch->orig.push_back(m.origSkin[mi]);
		}
		m.weightChanged = static_cast<std::uint32_t>(patch->verts.size());
		if (!t_quiet) {
			logger::info("  '{}': bone weights matched to the body{} on {} vertices ({} already matching; left alone: {} too far or on other bones, "
						 "{} where the body moves with bones the piece lacks, {} on physics or piece-only bones, {} not addressable in their partition)",
				m.name, m.matchRegion ? " in the pushed crotch area" : "", m.weightChanged, same, skFar, skLost, skPhysics, skPalette);
		}
		if (!patch->verts.empty()) {
			m.weightPatch = std::move(patch);
		}
	}

	bool WriteWeights(RE::NiSkinPartition* a_part, const WeightPatch& a_p, bool a_ours, std::string& a_why)
	{
		Layout L;
		if (!BuildLayout(a_part, L, a_why)) {
			return false;
		}
		if (!L.hasSkin) {
			a_why = "no skinning data in the vertices";
			return false;
		}
		if (!a_p.verts.empty() && a_p.verts.back() >= L.total) {
			a_why = "vertex count changed";
			return false;
		}
		std::vector<const Block*> uploads;
		if (!UnifySharedCopies(a_part, L, nullptr, uploads, a_why)) {
			return false;
		}
		RenderLock lock;
		ApplyPatchBytes(L, a_p, a_ours);
		for (auto* blk : uploads) {
			if (!Upload(blk->vertexBuffer, blk->raw, blk->count * L.stride)) {
				a_why = "vertex buffer update failed";
				return false;
			}
		}
		return true;
	}

	int WeightsMissing(RE::NiSkinPartition* a_part, const WeightPatch& a_p)
	{
		Layout      L;
		std::string why;
		if (!a_part || !BuildLayout(a_part, L, why) || !L.hasSkin || (!a_p.verts.empty() && a_p.verts.back() >= L.total)) {
			return -1;
		}
		int missing = 0;
		for (auto& blk : L.blocks) {
			auto k = static_cast<std::size_t>(std::lower_bound(a_p.verts.begin(), a_p.verts.end(), blk.offset) - a_p.verts.begin());
			for (; k < a_p.verts.size() && a_p.verts[k] < blk.offset + blk.count; ++k) {
				const auto l = a_p.verts[k] - blk.offset;
				if (std::memcmp(blk.raw + static_cast<std::size_t>(l) * L.stride + L.skinOffset, a_p.ours[k].data(), sizeof(SkinBytes)) != 0) {
					++missing;
				}
			}
		}
		return missing;
	}
}
