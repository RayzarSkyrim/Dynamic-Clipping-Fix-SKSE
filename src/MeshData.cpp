// Reading skinned meshes: vertex layouts, snapshots of a shape (Capture) and decoding them into the bind pose (Decode).
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	std::uint64_t RawDesc(const RE::BSGraphics::VertexDesc& a_desc)
	{
		std::uint64_t d;
		std::memcpy(&d, &a_desc, sizeof(d));
		return d;
	}

	bool BuildLayout(RE::NiSkinPartition* a_part, Layout& a_out, std::string& a_why)
	{
		if (!a_part || a_part->numPartitions == 0) {
			a_why = "no skin partitions";
			return false;
		}
		auto& p0 = a_part->partitions[0];
		if (!p0.buffData || !p0.buffData->rawVertexData || !p0.buffData->rawIndexData) {
			a_why = "no CPU vertex data";
			return false;
		}
		const auto desc = RawDesc(p0.buffData->vertexDesc);
		a_out.stride = static_cast<std::uint32_t>(desc & 0xF) * 4;
		a_out.fullPrec = p0.buffData->vertexDesc.HasFlag(RE::BSGraphics::Vertex::VF_FULLPREC);
		a_out.hasSkin = p0.buffData->vertexDesc.HasFlag(RE::BSGraphics::Vertex::VF_SKINNED);
		a_out.skinOffset = p0.buffData->vertexDesc.GetAttributeOffset(RE::BSGraphics::Vertex::VA_SKINNING);
		a_out.globalCount = a_part->vertexCount;
		if (a_out.stride < 8 || a_out.globalCount == 0) {
			a_why = "bad vertex layout";
			return false;
		}
		a_out.shared = true;
		for (std::uint32_t i = 0; i < a_part->numPartitions; ++i) {
			auto& pi = a_part->partitions[i];
			if (!pi.buffData || !pi.buffData->rawVertexData || !pi.buffData->rawIndexData) {
				a_why = "partition without CPU data";
				return false;
			}
			if (RawDesc(pi.buffData->vertexDesc) != desc) {
				a_why = "partitions use different vertex formats";
				return false;
			}
			if (pi.buffData->rawVertexData != p0.buffData->rawVertexData) {
				a_out.shared = false;
			}
		}
		a_out.partBlock.assign(a_part->numPartitions, 0);
		if (a_out.shared) {
			a_out.blocks.push_back({ 0, p0.buffData->rawVertexData, a_out.globalCount, 0, false, p0.buffData->vertexBuffer });
			a_out.total = a_out.globalCount;
			for (std::uint32_t i = 0; i < a_part->numPartitions; ++i) {
				auto& pi = a_part->partitions[i];
				for (std::uint32_t t = 0; t < pi.triangles * 3u; ++t) {
					if (pi.buffData->rawIndexData[t] >= a_out.globalCount) {
						a_why = "index outside vertex block";
						return false;
					}
				}
			}
			return true;
		}
		// one block per partition: local (partition.vertices) or a full copy (vertexCount)
		std::uint32_t offset = 0;
		for (std::uint32_t i = 0; i < a_part->numPartitions; ++i) {
			auto&         pi = a_part->partitions[i];
			std::uint32_t maxIdx = 0;
			for (std::uint32_t t = 0; t < pi.triangles * 3u; ++t) {
				maxIdx = std::max<std::uint32_t>(maxIdx, pi.buffData->rawIndexData[t]);
			}
			Block b;
			b.partition = i;
			b.raw = pi.buffData->rawVertexData;
			b.vertexBuffer = pi.buffData->vertexBuffer;
			if (pi.vertices > 0 && maxIdx < pi.vertices && pi.vertices < a_out.globalCount) {
				b.count = pi.vertices;
				b.localIndices = true;
			} else if (maxIdx < a_out.globalCount) {
				b.count = a_out.globalCount;
			} else {
				a_why = "index outside vertex block";
				return false;
			}
			b.offset = offset;
			offset += b.count;
			a_out.partBlock[i] = static_cast<std::uint32_t>(a_out.blocks.size());
			a_out.blocks.push_back(b);
		}
		a_out.total = offset;
		return true;
	}

	Vec ReadPos(const Layout& a_l, const Block& a_b, std::uint32_t a_i)
	{
		const std::uint8_t* v = a_b.raw + static_cast<std::size_t>(a_i) * a_l.stride;
		if (a_l.fullPrec) {
			float f[3];
			std::memcpy(f, v, sizeof(f));
			return { f[0], f[1], f[2] };
		}
		std::uint16_t h[3];
		std::memcpy(h, v, sizeof(h));
		return { HalfToFloat(h[0]), HalfToFloat(h[1]), HalfToFloat(h[2]) };
	}

	void WritePos(const Layout& a_l, const Block& a_b, std::uint32_t a_i, const Vec& a_v)
	{
		std::uint8_t* v = a_b.raw + static_cast<std::size_t>(a_i) * a_l.stride;
		if (a_l.fullPrec) {
			float f[3] = { a_v.x, a_v.y, a_v.z };
			std::memcpy(v, f, sizeof(f));
		} else {
			std::uint16_t h[3] = { FloatToHalf(a_v.x), FloatToHalf(a_v.y), FloatToHalf(a_v.z) };
			std::memcpy(v, h, sizeof(h));
		}
	}

	thread_local bool t_quiet = false;  // morph refreshes: per-shape detail lines are not logged

	// Largest bounding-box side of a set of points; negative when any point is not finite.
	float Extent(const std::vector<Vec>& a_pts)
	{
		Vec  mn{ kFar, kFar, kFar }, mx{ -kFar, -kFar, -kFar };
		bool any = false;
		for (auto& p : a_pts) {
			if (p.x >= kFar) {
				continue;
			}
			if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
				return -1.0f;
			}
			mn = { std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z) };
			mx = { std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z) };
			any = true;
		}
		return any ? std::max({ mx.x - mn.x, mx.y - mn.y, mx.z - mn.z }) : -1.0f;
	}

	bool Plausible(float a_extent) { return a_extent > 0.05f && a_extent < 1000.0f; }

	const char* SourceName(WeightSource a_s)
	{
		switch (a_s) {
		case WeightSource::kSkinData:
			return "skin data";
		case WeightSource::kVertexLocal:
			return "vertex data (partition bones)";
		default:
			return "vertex data (skin bones)";
		}
	}

	// Main thread only: copies what Decode needs. No conversions here.
	void ApplyPatchBytes(const Layout& a_l, const WeightPatch& a_p, bool a_ours)
	{
		if (!a_l.hasSkin || a_p.verts.empty()) {
			return;
		}
		const auto& bytes = a_ours ? a_p.ours : a_p.orig;
		for (auto& blk : a_l.blocks) {
			// patch vertices are ascending; find the first one inside this block
			auto k = static_cast<std::size_t>(std::lower_bound(a_p.verts.begin(), a_p.verts.end(), blk.offset) - a_p.verts.begin());
			for (; k < a_p.verts.size() && a_p.verts[k] < blk.offset + blk.count; ++k) {
				const auto l = a_p.verts[k] - blk.offset;
				std::memcpy(blk.raw + static_cast<std::size_t>(l) * a_l.stride + a_l.skinOffset, bytes[k].data(), sizeof(SkinBytes));
			}
		}
	}

	bool Capture(RE::BSGeometry* a_geom, RE::NiSkinPartition* a_base, Role a_role, RawShape& a_out, std::string& a_why,
		const std::vector<Vec>* a_minus, const WeightPatch* a_skinOrig)
	{
		auto& gd = a_geom->GetGeometryRuntimeData();
		auto  skin = gd.skinInstance.get();
		if (!skin || !skin->skinData || !skin->bones) {
			a_why = "not skinned";
			return false;
		}
		if (!BuildLayout(a_base, a_out.L, a_why)) {
			return false;
		}
		auto& L = a_out.L;
		a_out.blockData.resize(L.blocks.size());
		for (std::size_t i = 0; i < L.blocks.size(); ++i) {
			auto& blk = L.blocks[i];
			a_out.blockData[i].assign(blk.raw, blk.raw + static_cast<std::size_t>(blk.count) * L.stride);
			blk.raw = a_out.blockData[i].data();
		}
		if (a_skinOrig) {
			ApplyPatchBytes(L, *a_skinOrig, false);  // read with the shape's own weights
		}
		a_out.parts.resize(a_base->numPartitions);
		for (std::uint32_t p = 0; p < a_base->numPartitions; ++p) {
			auto& src = a_base->partitions[p];
			auto& dst = a_out.parts[p];
			dst.triangles = src.triangles;
			dst.idx.assign(src.buffData->rawIndexData, src.buffData->rawIndexData + src.triangles * 3u);
			if (src.bones && src.numBones) {
				dst.bones.assign(src.bones, src.bones + src.numBones);
			}
			if (src.vertexMap && src.vertices) {
				dst.vmap.assign(src.vertexMap, src.vertexMap + src.vertices);
			}
		}
		auto*      data = skin->skinData.get();
		const auto nb = data->GetBoneCount();
		a_out.bones.resize(nb);
		a_out.weights.resize(nb);
		for (std::uint32_t b = 0; b < nb; ++b) {
			if (auto bone = skin->bones[b]) {
				a_out.bones[b].t = bone->world * data->GetBoneDataSkinToBone(b);
				a_out.bones[b].ok = true;
				a_out.bones[b].name = bone->name.c_str();
				a_out.bones[b].node = bone;
			}
			if (auto* vw = data->GetBoneDataBoneVertData(b)) {
				a_out.weights[b].assign(vw, vw + data->GetBoneDataVerts(b));
			}
		}
		a_out.rootParentToSkin = data->rootParentToSkin;
		a_out.vertexCount = a_base->vertexCount;
		if (a_minus) {
			a_out.minus = *a_minus;
		}
		a_out.geom.reset(a_geom);
		a_out.skin.reset(skin);
		a_out.base.reset(a_base);
		a_out.expected = skin->skinPartition.get();
		a_out.name = a_geom->name.c_str();
		a_out.role = a_role;
		return true;
	}

	// Any thread: every way the data could be laid out is tried; only a result with a believable
	// size is used.
	bool Decode(RawShape& a_raw, Mesh& a_out, std::string& a_why)
	{
		Layout&    L = a_raw.L;
		for (std::size_t i = 0; i < L.blocks.size(); ++i) {
			L.blocks[i].raw = a_raw.blockData[i].data();  // in case the copy moved
		}
		const Role a_role = a_raw.role;
		const std::vector<Vec>* a_minus = a_raw.minus.empty() ? nullptr : &a_raw.minus;
		// --- vertex positions: precision flag first, the other encoding as a fallback
		std::vector<Vec> local(L.total);
		auto             readAll = [&](bool a_full) {
            L.fullPrec = a_full;
            for (auto& blk : L.blocks) {
                for (std::uint32_t l = 0; l < blk.count; ++l) {
                    local[blk.offset + l] = ReadPos(L, blk, l);
                }
            }
            return Extent(local);
		};
		const bool flagFull = L.fullPrec;
		float      localExt = readAll(flagFull);
		bool       precisionFromFlag = true;
		if (!Plausible(localExt)) {
			const float other = readAll(!flagFull);
			if (Plausible(other)) {
				localExt = other;
				precisionFromFlag = false;
			} else {
				a_why = std::format("vertex positions unreadable (size {:.1f} / {:.1f})", localExt, other);
				return false;
			}
		}
		if (a_minus && a_minus->size() == local.size()) {
			for (std::size_t i = 0; i < local.size(); ++i) {
				local[i] = local[i] - (*a_minus)[i];
			}
		}

		// --- which partition uses each mesh vertex (for partition-local bone indices)
		std::vector<std::int32_t> vpart(L.total, -1);
		for (std::uint32_t p = 0; p < a_raw.parts.size(); ++p) {
			auto&       part = a_raw.parts[p];
			const auto& blk = L.blocks[L.partBlock[p]];
			for (std::uint32_t t = 0; t < part.triangles * 3u; ++t) {
				const auto mi = blk.offset + part.idx[t];
				if (vpart[mi] < 0) {
					vpart[mi] = static_cast<std::int32_t>(p);
				}
			}
		}

		// --- bones
		const auto nb = static_cast<std::uint32_t>(a_raw.bones.size());
		struct BoneT
		{
			RE::NiTransform t;
			Mat3            lin;
			bool            ok = false;
		};
		std::vector<BoneT> T(nb);
		for (std::uint32_t b = 0; b < nb; ++b) {
			if (!a_raw.bones[b].ok) {
				continue;
			}
			T[b].t = a_raw.bones[b].t;
			const auto         o = T[b].t * RE::NiPoint3{ 0, 0, 0 };
			const RE::NiPoint3 axes[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
			for (int c = 0; c < 3; ++c) {
				const auto p = T[b].t * axes[c];
				T[b].lin.m[0][c] = p.x - o.x;
				T[b].lin.m[1][c] = p.y - o.y;
				T[b].lin.m[2][c] = p.z - o.z;
			}
			T[b].ok = std::isfinite(o.x) && std::isfinite(o.y) && std::isfinite(o.z);
		}

		std::vector<std::vector<std::pair<std::uint32_t, float>>> gw(L.globalCount);
		std::uint64_t                                             skinDataWeights = 0;
		for (std::uint32_t b = 0; b < nb; ++b) {
			const auto* vw = a_raw.weights[b].data();
			const auto  cnt = static_cast<std::uint32_t>(a_raw.weights[b].size());
			for (std::uint32_t k = 0; k < cnt; ++k) {
				if (vw[k].vert < L.globalCount && vw[k].weight > 0.0f && vw[k].weight <= 1.001f) {
					gw[vw[k].vert].push_back({ b, vw[k].weight });
					++skinDataWeights;
				}
			}
		}

		auto pose = [&](WeightSource a_src, std::vector<Vec>& a_world, std::vector<Mat3>& a_rot,
						std::vector<std::array<const char*, 4>>* a_bones = nullptr) {
			a_world.assign(L.total, Vec{ kFar, kFar, kFar });
			a_rot.assign(L.total, Mat3{});
			if (a_bones) {
				a_bones->assign(L.total, { nullptr, nullptr, nullptr, nullptr });
			}
			std::uint32_t unweighted = 0;
			for (auto& blk : L.blocks) {
				const auto& part = a_raw.parts[blk.partition];
				for (std::uint32_t l = 0; l < blk.count; ++l) {
					const auto                      mi = blk.offset + l;
					std::pair<std::uint32_t, float> w[8];
					int                             nw = 0;
					if (a_src == WeightSource::kSkinData) {
						std::int64_t g = -1;
						if (!blk.localIndices) {
							g = l;
						} else if (l < part.vmap.size()) {
							g = part.vmap[l];
						}
						if (g >= 0 && g < static_cast<std::int64_t>(L.globalCount)) {
							for (auto& e : gw[static_cast<std::size_t>(g)]) {
								if (nw < 8) {
									w[nw++] = e;
								}
							}
						}
					} else if (L.hasSkin) {
						const std::int32_t p = L.shared ? vpart[mi] : static_cast<std::int32_t>(blk.partition);
						const std::uint8_t* s = blk.raw + static_cast<std::size_t>(l) * L.stride + L.skinOffset;
						std::uint16_t       hw[4];
						std::uint8_t        bi[4];
						std::memcpy(hw, s, sizeof(hw));
						std::memcpy(bi, s + 8, sizeof(bi));
						for (int k = 0; k < 4; ++k) {
							const float wk = HalfToFloat(hw[k]);
							if (!(wk > 0.0f && wk <= 1.001f)) {
								continue;
							}
							if (a_src == WeightSource::kVertexGlobal) {
								w[nw++] = { bi[k], wk };
							} else if (p >= 0) {
								const auto& pp = a_raw.parts[static_cast<std::uint32_t>(p)];
								if (bi[k] < pp.bones.size()) {
									w[nw++] = { pp.bones[bi[k]], wk };
								}
							}
						}
					}
					const Vec& lp = local[mi];
					Vec        acc;
					Mat3       racc;
					float      sum = 0.0f;
					for (int k = 0; k < nw; ++k) {
						const auto b = w[k].first;
						if (b >= nb || !T[b].ok) {
							continue;
						}
						const auto wp = T[b].t * RE::NiPoint3{ lp.x, lp.y, lp.z };
						acc += Vec{ wp.x, wp.y, wp.z } * w[k].second;
						for (int r = 0; r < 3; ++r) {
							for (int c = 0; c < 3; ++c) {
								racc.m[r][c] += T[b].lin.m[r][c] * w[k].second;
							}
						}
						sum += w[k].second;
					}
					if (sum < 0.5f) {  // missing most of its weight: unusable
						++unweighted;
						continue;
					}
					if (a_bones) {
						std::sort(w, w + nw, [](auto& x, auto& y) { return x.second > y.second; });
						int nbones = 0;
						for (int k = 0; k < nw && nbones < 4; ++k) {
							const auto b = w[k].first;
							if (b < nb && T[b].ok && w[k].second >= 0.05f) {
								(*a_bones)[mi][nbones++] = a_raw.bones[b].name;
							}
						}
						if (a_raw.wantWeights) {
							if (a_out.wts.size() != L.total) {
								a_out.wts.assign(L.total, {});
							}
							auto& o = a_out.wts[mi];
							float tot = 0.0f;
							int   no = 0;
							for (int k = 0; k < nw && no < 4; ++k) {
								if (w[k].first < nb && T[w[k].first].ok) {
									o[no++] = { static_cast<std::uint16_t>(w[k].first), w[k].second };
									tot += w[k].second;
								}
							}
							for (int k = 0; k < no && tot > 0.0f; ++k) {
								o[k].second /= tot;
							}
						}
					}
					a_world[mi] = acc * (1.0f / sum);
					for (auto& row : racc.m) {
						for (auto& e : row) {
							e /= sum;
						}
					}
					a_rot[mi] = racc;
				}
			}
			return unweighted;
		};

		// --- pick the first weight source whose posed result is close to the mesh's own size
		std::vector<Vec>  world;
		std::vector<Mat3> rot;
		std::string       tried;
		bool              found = false;
		WeightSource      used{};
		std::uint32_t     unweighted = 0;
		float             posedExt = -1.0f;
		for (auto src : { WeightSource::kSkinData, WeightSource::kVertexLocal, WeightSource::kVertexGlobal }) {
			if (src == WeightSource::kSkinData && skinDataWeights == 0) {
				continue;
			}
			if (src != WeightSource::kSkinData && !L.hasSkin) {
				continue;
			}
			unweighted = pose(src, world, rot);
			posedExt = Extent(world);
			const float ratio = posedExt > 0.0f ? posedExt / localExt : -1.0f;
			tried += std::format("{}{}: {:.1f}", tried.empty() ? "" : ", ", SourceName(src), posedExt);
			if (unweighted < L.total / 2 && Plausible(posedExt) && ratio > 0.15f && ratio < 3.0f) {
				found = true;
				used = src;
				break;
			}
		}
		// --- bind pose: the neutral pose outfits are built around (BodySlide / Outfit Studio),
		// with the current body morphs included. Work is done here, not in the animated pose, so a
		// piece is only ever measured against the body directly under it.
		const auto& toSkin = a_raw.rootParentToSkin;
		const auto  fromSkin = toSkin.Invert();
		std::vector<Vec> bind(L.total);
		for (std::uint32_t i = 0; i < L.total; ++i) {
			const auto b = fromSkin * RE::NiPoint3{ local[i].x, local[i].y, local[i].z };
			bind[i] = { b.x, b.y, b.z };
		}
		const float bindExt = Extent(bind);
		if (!Plausible(bindExt)) {
			a_why = std::format("bind pose size {:.1f} is not believable - left unchanged", bindExt);
			return false;
		}
		// bind-pose push -> mesh push: the linear part of rootParentToSkin
		Mat3 toLocal;
		{
			const auto         o = toSkin * RE::NiPoint3{ 0, 0, 0 };
			const RE::NiPoint3 axes[3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
			for (int c = 0; c < 3; ++c) {
				const auto p = toSkin * axes[c];
				toLocal.m[0][c] = p.x - o.x;
				toLocal.m[1][c] = p.y - o.y;
				toLocal.m[2][c] = p.z - o.z;
			}
		}

		for (std::uint32_t p = 0; p < a_raw.parts.size(); ++p) {
			auto&       part = a_raw.parts[p];
			const auto& blk = L.blocks[L.partBlock[p]];
			const auto* idx = part.idx.data();
			for (std::uint32_t t = 0; t < part.triangles; ++t) {
				a_out.tris.push_back({ blk.offset + idx[t * 3], blk.offset + idx[t * 3 + 1], blk.offset + idx[t * 3 + 2] });
			}
		}

		a_out.geom = a_raw.geom;
		a_out.skin = a_raw.skin;
		a_out.base = a_raw.base;
		a_out.expected = a_raw.expected;
		a_out.name = a_raw.name;
		a_out.role = a_role;
		a_out.refresh = a_raw.refresh;
		a_out.torsoCover = a_raw.torsoCover;
		a_out.vertexCount = a_raw.vertexCount;
		a_out.gidx.resize(L.total);
		for (auto& blk : L.blocks) {
			for (std::uint32_t l = 0; l < blk.count; ++l) {
				a_out.gidx[blk.offset + l] = blk.count == a_raw.vertexCount ? l : blk.offset + l;
			}
		}
		if (a_raw.wantPosed && found) {
			a_out.posed = world;
		}
		a_out.fullPrec = L.fullPrec;
		if (found) {
			pose(used, world, rot, &a_out.bones);  // only to learn each vertex's main bones
		}
		a_out.boneNode.resize(nb);
		a_out.boneName.resize(nb);
		for (std::uint32_t b = 0; b < nb; ++b) {
			a_out.boneNode[b] = a_raw.bones[b].ok ? a_raw.bones[b].node : nullptr;
			a_out.boneName[b] = a_raw.bones[b].name;
		}
		a_out.matchWeights = a_raw.matchWeights;
		a_out.matchRegion = a_raw.matchRegion;
		if (a_raw.matchWeights && L.hasSkin) {
			// --- skinning bytes, partition bone lists, and which vertices share a slot in a GPU buffer
			a_out.origSkin.resize(L.total);
			for (auto& blk : L.blocks) {
				for (std::uint32_t l = 0; l < blk.count; ++l) {
					std::memcpy(a_out.origSkin[blk.offset + l].data(), blk.raw + static_cast<std::size_t>(l) * L.stride + L.skinOffset, sizeof(SkinBytes));
				}
			}
			a_out.partBones.resize(a_raw.parts.size());
			for (std::uint32_t p = 0; p < a_raw.parts.size(); ++p) {
				a_out.partBones[p] = a_raw.parts[p].bones;
			}
			a_out.wgroup.resize(L.total);
			{
				std::unordered_map<RE::ID3D11Buffer*, std::uint64_t> bufIds;
				std::unordered_map<std::uint64_t, std::uint32_t>     slots;
				for (std::uint32_t bi = 0; bi < L.blocks.size(); ++bi) {
					auto&         blk = L.blocks[bi];
					std::uint64_t id;
					if (blk.localIndices || !blk.vertexBuffer) {
						id = 0x100000000ull + bi;  // a block of its own
					} else {
						id = bufIds.try_emplace(blk.vertexBuffer, bufIds.size()).first->second;
					}
					for (std::uint32_t l = 0; l < blk.count; ++l) {
						const auto key = (id << 24) ^ l;
						a_out.wgroup[blk.offset + l] = slots.try_emplace(key, static_cast<std::uint32_t>(slots.size())).first->second;
					}
				}
				a_out.groupParts.assign(slots.size(), {});
			}
			for (std::uint32_t p = 0; p < a_raw.parts.size(); ++p) {
				auto&       part = a_raw.parts[p];
				const auto& blk = L.blocks[L.partBlock[p]];
				for (std::uint32_t t = 0; t < part.triangles * 3u; ++t) {
					auto& gp = a_out.groupParts[a_out.wgroup[blk.offset + part.idx[t]]];
					if (gp.empty() || gp.back() != p) {
						if (std::find(gp.begin(), gp.end(), static_cast<std::uint16_t>(p)) == gp.end()) {
							gp.push_back(static_cast<std::uint16_t>(p));
						}
					}
				}
			}
			// --- how the GPU reads the bone indices: checked against the skin data's own weights
			// (strongest bone of each vertex), so weights are only ever written in the format in use
			auto topBone = [&](std::uint32_t a_mi, int a_fmt) -> std::int64_t {
				const auto& sb = a_out.origSkin[a_mi];
				std::uint16_t hw[4];
				std::memcpy(hw, sb.data(), sizeof(hw));
				const auto& gp = a_out.groupParts[a_out.wgroup[a_mi]];
				float        best = 0.0f;
				std::int64_t bone = -1;
				for (int k = 0; k < 4; ++k) {
					const float w = HalfToFloat(hw[k]);
					if (!(w > best && w <= 1.001f)) {
						continue;
					}
					const auto idx = sb[8 + k];
					std::int64_t b = -1;
					if (a_fmt == 2) {
						b = idx;
					} else if (!gp.empty() && idx < a_out.partBones[gp[0]].size()) {
						b = a_out.partBones[gp[0]][idx];
					}
					if (b >= 0 && b < static_cast<std::int64_t>(nb)) {
						best = w;
						bone = b;
					}
				}
				return bone;
			};
			if (skinDataWeights > 0) {
				std::uint32_t sampled = 0, localOk = 0, globalOk = 0;
				for (auto& blk : L.blocks) {
					const auto& part = a_raw.parts[blk.partition];
					const std::uint32_t step = std::max<std::uint32_t>(1, L.total / 4000);
					for (std::uint32_t l = 0; l < blk.count; l += step) {
						const auto   mi = blk.offset + l;
						std::int64_t g = blk.localIndices ? (l < part.vmap.size() ? part.vmap[l] : -1) : l;
						if (g < 0 || g >= static_cast<std::int64_t>(L.globalCount) || gw[static_cast<std::size_t>(g)].empty() || a_out.groupParts[a_out.wgroup[mi]].empty()) {
							continue;
						}
						const auto& gv = gw[static_cast<std::size_t>(g)];
						const auto top = std::max_element(gv.begin(), gv.end(), [](auto& x, auto& y) { return x.second < y.second; })->first;
						++sampled;
						localOk += topBone(mi, 1) == top ? 1 : 0;
						globalOk += topBone(mi, 2) == top ? 1 : 0;
					}
				}
				const auto bestOk = std::max(localOk, globalOk);
				if (sampled >= 8 && bestOk * 10 >= sampled * 8) {
					a_out.vfmt = localOk >= globalOk ? 1 : 2;
				}
			} else if (found && used != WeightSource::kSkinData) {
				a_out.vfmt = used == WeightSource::kVertexLocal ? 1 : 2;
			}
		}
		a_out.world = std::move(bind);
		if (a_role == Role::kInflate) {
			// rot maps a mesh-space push to a bind-pose push; ApplyMesh inverts it
			Mat3 inv;
			if (!toLocal.Inverse(inv)) {
				a_why = "bind transform cannot be inverted";
				return false;
			}
			a_out.rot.assign(L.total, inv);
		}
		if (!t_quiet)
		logger::info("  '{}' {}: {} vertices ({} {} block(s), {} positions{}), {} triangles, size {:.1f}, bones {}{}", a_out.name,
			a_role == Role::kCullBody ? "[cull body]" : a_role == Role::kCover ? "[cover]" :
			a_role == Role::kInflate  ? "[push out]" :
                                        "[body surface]",
			L.total, L.blocks.size(), L.shared ? "shared" : "per-partition", L.fullPrec ? "full" : "half",
			precisionFromFlag ? "" : ", not as flagged", a_out.tris.size(), bindExt,
			found ? std::format("via {} (posed {:.1f})", SourceName(used), posedExt) : std::format("unknown ({})", tried.empty() ? "no weights" : tried),
			unweighted ? std::format(", {} unweighted", unweighted) : "");
		return true;
	}
}
