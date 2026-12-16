// Result cache and writing results into private copies of the shapes (GPU upload included).
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	// ---------------------------------------------------------------- result cache

	std::uint64_t HashMix(std::uint64_t a_h, std::uint64_t a_v)
	{
		a_h ^= a_v + 0x9E3779B97F4A7C15ull + (a_h << 6) + (a_h >> 2);
		return a_h;
	}

	std::uint64_t HashFloats(std::initializer_list<float> a_values)
	{
		std::uint64_t h = 1469598103934665603ull;
		for (float f : a_values) {
			h = HashMix(h, static_cast<std::uint64_t>(std::llround(static_cast<double>(f) * 1000.0)));
		}
		return h;
	}

	std::uint64_t HashMesh(const Mesh& a_m)
	{
		std::uint64_t h = HashMix(1469598103934665603ull, a_m.world.size());
		h = HashMix(h, a_m.tris.size());
		for (auto& p : a_m.world) {
			if (p.x >= kFar) {
				continue;
			}
			h = HashMix(h, static_cast<std::uint64_t>(std::llround(static_cast<double>(p.x) * 1000.0)));
			h = HashMix(h, static_cast<std::uint64_t>(std::llround(static_cast<double>(p.y) * 1000.0)));
			h = HashMix(h, static_cast<std::uint64_t>(std::llround(static_cast<double>(p.z) * 1000.0)));
		}
		return h;
	}

	std::mutex                                     g_cacheLock;
	std::unordered_map<std::uint64_t, CacheEntry>  g_cache;

	bool CacheGet(std::uint64_t a_key, Mesh& a_m)
	{
		std::scoped_lock l(g_cacheLock);
		auto             it = g_cache.find(a_key);
		if (it == g_cache.end()) {
			return false;
		}
		a_m.culled = it->second.culled;
		a_m.disp = it->second.disp;
		a_m.changed = it->second.changed;
		a_m.weightPatch = it->second.weights;
		a_m.weightChanged = it->second.weightChanged;
		return true;
	}

	void CachePut(std::uint64_t a_key, const Mesh& a_m)
	{
		std::scoped_lock l(g_cacheLock);
		if (g_cache.size() > 256) {
			g_cache.clear();
		}
		g_cache[a_key] = { a_m.culled, a_m.disp, a_m.changed, a_m.weightPatch, a_m.weightChanged };
	}

	bool Upload(RE::ID3D11Buffer* a_buffer, const void* a_data, std::uint32_t a_size)
	{
		RenderLock lock;
		auto buf = reinterpret_cast<::ID3D11Buffer*>(a_buffer);
		auto dev = reinterpret_cast<::ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
		if (!buf || !dev) {
			return false;
		}
		D3D11_BUFFER_DESC d{};
		buf->GetDesc(&d);
		if (d.ByteWidth < a_size) {
			logger::warn("  buffer smaller than data ({} < {})", d.ByteWidth, a_size);
			return false;
		}
		::ID3D11DeviceContext* ctx = nullptr;
		dev->GetImmediateContext(&ctx);
		if (!ctx) {
			return false;
		}
		bool ok = false;
		if (d.Usage == D3D11_USAGE_DEFAULT) {
			D3D11_BOX box{ 0, 0, 0, a_size, 1, 1 };
			ctx->UpdateSubresource(buf, 0, &box, a_data, 0, 0);
			ok = true;
		} else if (d.Usage == D3D11_USAGE_DYNAMIC && a_size == d.ByteWidth) {
			D3D11_MAPPED_SUBRESOURCE map{};
			if (SUCCEEDED(ctx->Map(buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
				std::memcpy(map.pData, a_data, a_size);
				ctx->Unmap(buf, 0);
				ok = true;
			}
		} else {
			logger::warn("  buffer usage {} cannot be updated in this build", static_cast<int>(d.Usage));
		}
		ctx->Release();
		return ok;
	}

	bool UnifySharedCopies(RE::NiSkinPartition* a_part, const Layout& a_l, std::vector<Vec>* a_push, std::vector<const Block*>& a_uploads, std::string& a_why)
	{
		a_uploads.clear();
		std::vector<std::vector<const Block*>> groups;
		{
			std::unordered_map<RE::ID3D11Buffer*, std::size_t> index;
			for (auto& blk : a_l.blocks) {
				auto [it, inserted] = index.try_emplace(blk.vertexBuffer, groups.size());
				if (inserted) {
					groups.emplace_back();
				}
				groups[it->second].push_back(&blk);
			}
		}
		for (auto& g : groups) {
			a_uploads.push_back(g.front());
			if (g.size() < 2) {
				continue;
			}
			std::vector<const Block*> copies;  // distinct CPU copies drawing from this buffer
			for (auto* b : g) {
				if (b->localIndices || b->count != g.front()->count) {
					a_why = "vertex buffer shared by different blocks";
					return false;
				}
				if (std::none_of(copies.begin(), copies.end(), [&](const Block* c) { return c->raw == b->raw; })) {
					copies.push_back(b);
				}
			}
			if (copies.size() < 2 || !a_push) {
				continue;
			}
			const std::uint32_t count = g.front()->count;
			std::vector<std::vector<bool>> drawn(copies.size(), std::vector<bool>(count, false));
			for (std::size_t c = 0; c < copies.size(); ++c) {
				for (auto* b : g) {
					if (b->raw != copies[c]->raw) {
						continue;
					}
					auto& part = a_part->partitions[b->partition];
					for (std::uint32_t t = 0; t < part.triangles * 3u; ++t) {
						const auto v = part.buffData->rawIndexData[t];
						if (v < count) {
							drawn[c][v] = true;
						}
					}
				}
			}
			auto& push = *a_push;
			for (std::uint32_t i = 0; i < count; ++i) {
				Vec   best{};
				bool  bestDrawn = false;
				float bestLen = -1.0f;
				for (std::size_t c = 0; c < copies.size(); ++c) {
					const Vec&  d = push[copies[c]->offset + i];
					const float len = d.Dot(d);
					const bool  dr = drawn[c][i];
					if ((dr && !bestDrawn) || (dr == bestDrawn && len > bestLen)) {
						best = d;
						bestDrawn = dr;
						bestLen = len;
					}
				}
				for (auto* b : g) {
					push[b->offset + i] = best;
				}
			}
		}
		return true;
	}

	// Builds a modified deep copy of the mesh's base partition and attaches it.
	bool ApplyMesh(Mesh& a_m, float a_maxPush, std::string& a_why)
	{
		if (a_m.skin->skinPartition.get() != a_m.expected) {
			a_why = "another mod replaced the shape while computing";
			return false;
		}
		RE::NiPointer<RE::NiObject> copyObj;
		a_m.base->CreateDeepCopy(copyObj);
		auto copy = copyObj ? netimmerse_cast<RE::NiSkinPartition*>(copyObj.get()) : nullptr;
		if (!copy || copy->numPartitions != a_m.base->numPartitions) {
			a_why = "deep copy failed";
			return false;
		}
		for (std::uint32_t p = 0; p < copy->numPartitions; ++p) {
			auto* nb = copy->partitions[p].buffData;
			auto* ob = a_m.base->partitions[p].buffData;
			if (!nb || nb == ob || nb->rawVertexData == ob->rawVertexData || nb->rawIndexData == ob->rawIndexData ||
				nb->vertexBuffer == ob->vertexBuffer || nb->indexBuffer == ob->indexBuffer) {
				a_why = "deep copy shares buffers with the original";
				return false;
			}
		}
		Layout L;
		if (!BuildLayout(copy, L, a_why)) {
			return false;
		}
		L.fullPrec = a_m.fullPrec;
		if (L.total != a_m.world.size()) {
			a_why = "copy layout differs";
			return false;
		}

		if (a_m.role == Role::kCullBody) {
			std::uint32_t t0 = 0;
			for (std::uint32_t p = 0; p < copy->numPartitions; ++p) {
				auto& part = copy->partitions[p];
				auto* idx = part.buffData->rawIndexData;
				bool  any = false;
				for (std::uint32_t t = 0; t < part.triangles; ++t) {
					if (a_m.culled[t0 + t]) {
						idx[t * 3 + 1] = idx[t * 3];
						idx[t * 3 + 2] = idx[t * 3];  // degenerate: draws nothing
						any = true;
						if (a_m.culledRefs.size() < 256) {
							a_m.culledRefs.push_back({ p, t });
						}
					}
				}
				t0 += part.triangles;
				if (any && !Upload(part.buffData->indexBuffer, idx, part.triangles * 3u * sizeof(std::uint16_t))) {
					a_why = "index buffer update failed";
					return false;
				}
			}
		} else {
			std::vector<const Block*> uploads;
			if (a_m.role == Role::kInflate) {
				// local push = inverse(blended skin transform) * world push, capped as a safety net
				const float cap = std::max(a_maxPush * 2.0f, 0.01f);
				a_m.localPush.assign(L.total, Vec{});
				for (auto& blk : L.blocks) {
					for (std::uint32_t l = 0; l < blk.count; ++l) {
						const auto  mi = blk.offset + l;
						const Vec&  d = a_m.disp[mi];
						if (d.Dot(d) <= 1e-8f) {
							continue;
						}
						Mat3 inv;
						if (!a_m.rot[mi].Inverse(inv)) {
							continue;
						}
						Vec         ld = inv.Mul(d);
						const float len = ld.Len();
						if (!std::isfinite(len)) {
							continue;
						}
						a_m.localPush[mi] = len > cap ? ld * (cap / len) : ld;
					}
				}
				if (!UnifySharedCopies(copy, L, &a_m.localPush, uploads, a_why)) {
					return false;
				}
				for (auto& blk : L.blocks) {
					for (std::uint32_t l = 0; l < blk.count; ++l) {
						const Vec& ld = a_m.localPush[blk.offset + l];
						if (ld.Dot(ld) <= 0.0f) {
							continue;
						}
						const Vec before = ReadPos(L, blk, l);
						WritePos(L, blk, l, before + ld);
						if (a_m.samples.size() < 128) {
							a_m.samples.push_back({ static_cast<std::uint32_t>(&blk - L.blocks.data()), l, before, ReadPos(L, blk, l) });
						}
					}
				}
			} else if (!UnifySharedCopies(copy, L, nullptr, uploads, a_why)) {
				return false;
			}
			if (a_m.weightPatch && !a_m.weightPatch->Empty()) {
				if (!L.hasSkin || a_m.weightPatch->verts.back() >= L.total) {
					a_why = "bone weights could not be written";
					return false;
				}
				ApplyPatchBytes(L, *a_m.weightPatch, true);
			}
			for (auto* blk : uploads) {
				if (!Upload(blk->vertexBuffer, blk->raw, blk->count * L.stride)) {
					a_why = "vertex buffer update failed";
					return false;
				}
			}
		}
		RenderLock lock(a_m.skin.get());
		Bury(a_m.skin->skinPartition);
		a_m.skin->skinPartition.reset(copy);
		return true;
	}

	// Adds (a_sign 1) or removes (-1) a recorded push directly in a partition another mod has just
	// built for this actor (RaceMenu morphs build a fresh copy each time). No new copy or GPU buffers.
	bool PushInPlace(RE::NiSkinPartition* a_part, bool a_fullPrec, const std::vector<Vec>& a_push, float a_sign, std::string& a_why)
	{
		Layout L;
		if (!BuildLayout(a_part, L, a_why)) {
			return false;
		}
		L.fullPrec = a_fullPrec;
		if (L.total != a_push.size()) {
			a_why = "vertex count changed";
			return false;
		}
		std::vector<const Block*> uploads;
		if (!UnifySharedCopies(a_part, L, nullptr, uploads, a_why)) {  // the recorded push is unified already
			return false;
		}
		RenderLock lock;
		for (auto& blk : L.blocks) {
			for (std::uint32_t l = 0; l < blk.count; ++l) {
				const Vec& d = a_push[blk.offset + l];
				if (d.Dot(d) > 0.0f) {
					WritePos(L, blk, l, ReadPos(L, blk, l) + d * a_sign);
				}
			}
		}
		for (auto* blk : uploads) {
			if (!Upload(blk->vertexBuffer, blk->raw, blk->count * L.stride)) {
				a_why = "vertex buffer update failed";
				return false;
			}
		}
		return true;
	}

	// Sends a shape's CPU index data to its GPU index buffers, so what is drawn matches what we
	// checked (used when another mod's rebuild is adopted).
	bool ReuploadIndices(RE::NiSkinPartition* a_part)
	{
		RenderLock lock;
		for (std::uint32_t p = 0; p < a_part->numPartitions; ++p) {
			auto& part = a_part->partitions[p];
			if (!part.buffData || !part.buffData->rawIndexData || !part.buffData->indexBuffer) {
				return false;
			}
			if (!Upload(part.buffData->indexBuffer, part.buffData->rawIndexData, part.triangles * 3u * sizeof(std::uint16_t))) {
				return false;
			}
		}
		return true;
	}
}
