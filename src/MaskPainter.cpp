// Keep-visible mask painter window: body view, brush, posing, armor overlay.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	namespace Paint
	{

		std::mutex               lock;
		std::shared_ptr<Session> g_pending;  // built on the main thread, picked up by the window
		std::string              g_message;  // guarded by lock
		std::vector<std::uint8_t> g_carry;   // guarded by lock: painting kept across a re-read
		std::shared_ptr<Session> g_session;  // render (ImGui) thread only
		std::atomic<bool>        g_building{ false };
		SKSEMenuFramework::Model::WindowInterface* g_window = nullptr;
		float                    g_brush = 3.0f;  // world units
		bool                     g_erase = false;
		bool                     g_mirror = true;
		int                      g_display = 0;   // 0 solid, 1 solid + wireframe, 2 wireframe
		bool                     g_showCulled = false;
		bool                     g_showArmor = false;  // never saved; off again after loading a save
		float                    g_armorAlpha = 0.55f;

		// pose: render thread only; kept until Reset Pose, another save, or another actor
		bool                                    g_posing = false;
		std::map<std::string, RE::NiMatrix3>    g_pose;  // bone name -> rotation in the bone's own axes
		RE::FormID                              g_poseActor = 0;
		std::uint64_t                           g_poseVersion = 1;
		std::string                             g_selBone;
		std::atomic<bool>                       g_poseReset{ false };  // set from other threads

		void ResetPose()
		{
			g_pose.clear();
			g_selBone.clear();
			++g_poseVersion;
		}

		RE::NiMatrix3 AxisAngle(int a_axis, float a_angle)
		{
			RE::NiMatrix3 m;
			const float   c = std::cos(a_angle), s = std::sin(a_angle);
			const int     i = a_axis, j = (a_axis + 1) % 3, k = (a_axis + 2) % 3;
			for (int r = 0; r < 3; ++r) {
				for (int q = 0; q < 3; ++q) {
					m.entry[r][q] = r == q ? 1.0f : 0.0f;
				}
			}
			m.entry[j][j] = c;
			m.entry[j][k] = -s;
			m.entry[k][j] = s;
			m.entry[k][k] = c;
			(void)i;
			return m;
		}

		RE::NiMatrix3 MulM(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			RE::NiMatrix3 o;
			for (int r = 0; r < 3; ++r) {
				for (int q = 0; q < 3; ++q) {
					o.entry[r][q] = a.entry[r][0] * b.entry[0][q] + a.entry[r][1] * b.entry[1][q] + a.entry[r][2] * b.entry[2][q];
				}
			}
			return o;
		}

		RE::NiMatrix3 TransM(const RE::NiMatrix3& a)
		{
			RE::NiMatrix3 o;
			for (int r = 0; r < 3; ++r) {
				for (int q = 0; q < 3; ++q) {
					o.entry[r][q] = a.entry[q][r];
				}
			}
			return o;
		}

		// Rotation part of a bone frame without its scale.
		RE::NiMatrix3 PureRot(const RE::NiTransform& a_t)
		{
			RE::NiMatrix3 r = a_t.rotate;
			for (int q = 0; q < 3; ++q) {
				const float l = std::sqrt(r.entry[0][q] * r.entry[0][q] + r.entry[1][q] * r.entry[1][q] + r.entry[2][q] * r.entry[2][q]);
				if (l > 1e-6f) {
					for (int w = 0; w < 3; ++w) {
						r.entry[w][q] /= l;
					}
				}
			}
			return r;
		}

		void Normals(Session& S)
		{
			S.nrm.assign(S.count, Vec{});
			S.fn.resize(S.tris.size());
			for (std::size_t i = 0; i < S.tris.size(); ++i) {
				auto&      g = S.tris[i];
				const auto n = (S.pos[g[1]] - S.pos[g[0]]).Cross(S.pos[g[2]] - S.pos[g[0]]) * S.wind;
				S.fn[i] = n.Norm();
				for (auto v : g) {
					S.nrm[v] += n;
				}
			}
			for (auto& n : S.nrm) {
				n = n.Norm();
			}
		}

		// Shown positions: the bind pose, or the bind pose skinned with the user's bone rotations.
		void ApplyPose(Session& S)
		{
			const std::uint64_t want = g_posing ? g_poseVersion : 0;
			if (S.poseApplied == want) {
				return;
			}
			S.poseApplied = want;
			S.boneM.assign(S.bones.size(), RE::NiTransform{});
			for (std::size_t i = 0; i < S.bones.size(); ++i) {
				auto&           B = S.bones[i];
				RE::NiTransform local;  // rotation about the joint, in the bone's own axes
				if (g_posing) {
					if (auto it = g_pose.find(B.name); it != g_pose.end()) {
						const auto br = PureRot(B.bind);
						local.rotate = MulM(MulM(br, it->second), TransM(br));
						const auto p = B.bind.translate;
						local.translate = p - local.rotate * p;
					}
				}
				S.boneM[i] = B.parent >= 0 ? S.boneM[static_cast<std::size_t>(B.parent)] * local : local;
			}
			const bool posed = g_posing && !g_pose.empty();
			for (auto& A : S.armor) {
				if (!posed) {
					A.pos = A.bind;
				} else {
					A.pos.resize(A.bind.size());
					for (std::size_t v = 0; v < A.bind.size(); ++v) {
						Vec   acc;
						float tot = 0.0f;
						for (auto& [b, w] : A.wts[v]) {
							if (w > 0.0f && b < S.boneM.size()) {
								acc += ToVec(S.boneM[b] * ToNi(A.bind[v])) * w;
								tot += w;
							}
						}
						A.pos[v] = tot > 0.0f ? acc * (1.0f / tot) : A.bind[v];
					}
				}
				A.nrm.assign(A.pos.size(), Vec{});
				for (auto& t : A.tris) {
					const auto n = (A.pos[t[1]] - A.pos[t[0]]).Cross(A.pos[t[2]] - A.pos[t[0]]);
					for (auto v : t) {
						A.nrm[v] += n;
					}
				}
				for (auto& n : A.nrm) {
					n = n.Norm();
				}
			}
			if (!posed || S.wts.size() != S.count) {
				S.pos = S.bind;
			} else {
				S.pos.resize(S.count);
				for (std::uint32_t v = 0; v < S.count; ++v) {
					Vec   acc;
					float tot = 0.0f;
					for (auto& [b, w] : S.wts[v]) {
						if (w > 0.0f && b < S.boneM.size()) {
							acc += ToVec(S.boneM[b] * ToNi(S.bind[v])) * w;
							tot += w;
						}
					}
					S.pos[v] = tot > 0.0f ? acc * (1.0f / tot) : S.bind[v];
				}
			}
			Normals(S);
			S.order.clear();
		}

		void SetView(Session& a_s, float a_yaw)
		{
			a_s.yaw = a_yaw;
			a_s.pitch = 0.05f;
			a_s.target = a_s.center;
			a_s.dist = a_s.size * 2.1f;
		}

		// main thread
		void Build(RE::FormID a_actor, const RE::TESForm* a_item)
		{
			auto finish = [&](std::shared_ptr<Session> a_s, std::string a_msg) {
				std::scoped_lock l(lock);
				if (a_s && g_carry.size() == a_s->count) {
					a_s->mask = g_carry;
					a_s->dirty = true;
				}
				g_carry.clear();
				g_pending = std::move(a_s);
				g_message = std::move(a_msg);
				g_building = false;
			};
			auto actor = RE::TESForm::LookupByID<RE::Actor>(a_actor);
			if (!actor || !actor->Is3DLoaded() || !a_item) {
				return finish(nullptr, I18n::T("Actor not loaded."));
			}
			std::vector<ShapeEntry> entries;
			{
				const bool prev = t_quiet;
				t_quiet = true;
				Classify(actor, CopySettings(), &entries);
				t_quiet = prev;
			}
			RE::BSGeometry* body = nullptr;
			for (auto& e : entries) {
				if (e.skin && e.reason == "body") {
					body = e.geom;
					break;
				}
			}
			if (!body) {
				return finish(nullptr, I18n::T("No body shape found to paint on."));
			}
			auto* skin = body->GetGeometryRuntimeData().skinInstance.get();
			auto* part = skin->skinPartition.get();
			// the fix's hidden triangles: read the whole body, and note which ones are hidden now
			const Modified* mod = nullptr;
			if (auto it = g_states.find(a_actor); it != g_states.end()) {
				for (auto& md : it->second.mods) {
					if (md.geom.get() == body && md.role == Role::kCullBody && md.ours && md.original && part == md.ours.get() &&
						md.original->numPartitions == part->numPartitions) {
						mod = &md;
					}
				}
			}
			std::vector<std::uint8_t> hidden;
			if (mod) {
				for (std::uint32_t p = 0; p < part->numPartitions; ++p) {
					const auto* cur = part->partitions[p].buffData->rawIndexData;
					const auto* org = mod->original->partitions[p].buffData->rawIndexData;
					for (std::uint32_t t = 0; t < part->partitions[p].triangles; ++t) {
						const bool degenerate = cur[t * 3 + 1] == cur[t * 3] && cur[t * 3 + 2] == cur[t * 3];
						const bool wasDegenerate = org[t * 3 + 1] == org[t * 3] && org[t * 3 + 2] == org[t * 3];
						hidden.push_back(degenerate && !wasDegenerate ? 1 : 0);
					}
				}
			}
			RawShape    raw;
			std::string why;
			{
				IndexRestore restore(mod);
				if (!Capture(body, part, Role::kReference, raw, why)) {
					return finish(nullptr, I18n::F("Could not read the body: {}", why));
				}
			}
			raw.wantWeights = true;
			Mesh m;
			if (!Decode(raw, m, why) || m.gidx.size() != m.world.size()) {
				return finish(nullptr, I18n::F("Could not read the body: {}", why));
			}
			auto  sess = std::make_shared<Session>();
			auto& S = *sess;
			S.actor = a_actor;
			S.item = a_item;
			S.armorName = a_item->GetName();
			S.bodyName = body->name.c_str();
			S.bodyId = BodyIdOf(body);
			S.count = m.vertexCount;
			S.bind.assign(S.count, Vec{});
			S.has.assign(S.count, 0);
			S.mask.assign(S.count, 0);
			std::vector<std::array<std::pair<std::uint16_t, float>, 4>> skinW(S.count);
			for (std::uint32_t i = 0; i < m.world.size(); ++i) {
				const auto g = m.gidx[i];
				if (g < S.count && !S.has[g]) {
					S.bind[g] = m.world[i];
					S.has[g] = 1;
					if (i < m.wts.size()) {
						skinW[g] = m.wts[i];
					}
				}
			}
			Vec lo{ kFar, kFar, kFar }, hi{ -kFar, -kFar, -kFar };
			for (std::uint32_t v = 0; v < S.count; ++v) {
				if (S.has[v]) {
					const auto& p = S.bind[v];
					lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
					hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
				}
			}
			S.center = (lo + hi) * 0.5f;
			S.size = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1.0f });
			// triangles in body vertex numbers, winding checked against the outside
			double out = 0.0;
			for (std::size_t ti = 0; ti < m.tris.size(); ++ti) {
				auto&                        t = m.tris[ti];
				std::array<std::uint32_t, 3> g{ m.gidx[t[0]], m.gidx[t[1]], m.gidx[t[2]] };
				if (g[0] >= S.count || g[1] >= S.count || g[2] >= S.count || g[0] == g[1] || g[1] == g[2] || g[0] == g[2]) {
					continue;
				}
				const auto n = (S.bind[g[1]] - S.bind[g[0]]).Cross(S.bind[g[2]] - S.bind[g[0]]);
				const auto c = (S.bind[g[0]] + S.bind[g[1]] + S.bind[g[2]]) * (1.0f / 3.0f);
				out += n.Dot(c - S.center);
				S.tris.push_back(g);
				const std::uint8_t h = ti < hidden.size() && hidden.size() == m.tris.size() ? hidden[ti] : 0;
				S.triCulled.push_back(h);
				S.culledCount += h;
			}
			if (S.tris.empty()) {
				return finish(nullptr, I18n::T("The body has no triangles to draw."));
			}
			S.wind = out < 0.0 ? -1.0f : 1.0f;
			S.pos = S.bind;
			Normals(S);

			// mirror partner of each vertex (same spot on the other side)
			{
				std::unordered_map<std::int64_t, std::vector<std::uint32_t>> grid;
				auto cell = [](float a) { return static_cast<std::int64_t>(std::floor(a)); };
				auto key = [](std::int64_t x, std::int64_t y, std::int64_t z) { return (x & 0x1FFFFF) | ((y & 0x1FFFFF) << 21) | ((z & 0x1FFFFF) << 42); };
				for (std::uint32_t v = 0; v < S.count; ++v) {
					if (S.has[v]) {
						grid[key(cell(S.bind[v].x), cell(S.bind[v].y), cell(S.bind[v].z))].push_back(v);
					}
				}
				S.mirror.assign(S.count, -1);
				for (std::uint32_t v = 0; v < S.count; ++v) {
					if (!S.has[v]) {
						continue;
					}
					const Vec q{ 2.0f * S.center.x - S.bind[v].x, S.bind[v].y, S.bind[v].z };
					float     best = 0.6f * 0.6f;
					for (std::int64_t dx = -1; dx <= 1; ++dx) {
						for (std::int64_t dy = -1; dy <= 1; ++dy) {
							for (std::int64_t dz = -1; dz <= 1; ++dz) {
								auto it = grid.find(key(cell(q.x) + dx, cell(q.y) + dy, cell(q.z) + dz));
								if (it == grid.end()) {
									continue;
								}
								for (auto u : it->second) {
									const auto d = S.bind[u] - q;
									if (d.Dot(d) < best) {
										best = d.Dot(d);
										S.mirror[v] = static_cast<std::int32_t>(u);
									}
								}
							}
						}
					}
				}
			}

			// bones weighted to this body (no other shape counts), with their nearest weighted ancestor
			std::unordered_map<RE::NiAVObject*, std::int32_t> nodeBone;  // skeleton node -> index into S.bones
			{
				auto*      data = skin->skinData.get();
				const auto nb = data->GetBoneCount();
				std::vector<float> wsum(nb, 0.0f);
				for (auto& a : skinW) {
					for (auto& [b, w] : a) {
						if (b < nb) {
							wsum[b] += w;
						}
					}
				}
				const auto fromSkin = data->rootParentToSkin.Invert();
				std::unordered_map<RE::NiAVObject*, std::uint32_t> nodeToSkin;
				for (std::uint32_t b = 0; b < nb; ++b) {
					if (skin->bones[b] && wsum[b] > 0.01f) {
						nodeToSkin[skin->bones[b]] = b;
					}
				}
				std::vector<std::int32_t> skinToIdx(nb, -1);
				struct Tmp
				{
					std::uint32_t skinIdx;
					std::int32_t  parentSkin;
					int           depth;
				};
				std::vector<Tmp> tmp;
				for (auto& [node, b] : nodeToSkin) {
					std::int32_t parentSkin = -1;
					for (auto* p = node->parent; p; p = p->parent) {
						if (auto it = nodeToSkin.find(p); it != nodeToSkin.end()) {
							parentSkin = static_cast<std::int32_t>(it->second);
							break;
						}
					}
					int depth = 0;
					for (auto* p = node->parent; p; p = p->parent) {
						++depth;
					}
					tmp.push_back({ b, parentSkin, depth });
				}
				std::sort(tmp.begin(), tmp.end(), [](auto& a, auto& c) { return a.depth != c.depth ? a.depth < c.depth : a.skinIdx < c.skinIdx; });
				for (auto& t : tmp) {
					skinToIdx[t.skinIdx] = static_cast<std::int32_t>(S.bones.size());
					PBone pb;
					pb.name = skin->bones[t.skinIdx]->name.c_str();
					pb.bind = fromSkin * data->GetBoneDataSkinToBone(t.skinIdx).Invert();
					S.bones.push_back(std::move(pb));
				}
				for (auto& [node, b] : nodeToSkin) {
					nodeBone[node] = skinToIdx[b];
				}
				for (auto& t : tmp) {
					auto& pb = S.bones[static_cast<std::size_t>(skinToIdx[t.skinIdx])];
					pb.parent = t.parentSkin >= 0 ? skinToIdx[static_cast<std::size_t>(t.parentSkin)] : -1;
					pb.depth = pb.parent >= 0 ? S.bones[static_cast<std::size_t>(pb.parent)].depth + 1 : 0;
				}
				S.wts.assign(S.count, {});
				for (std::uint32_t v = 0; v < S.count; ++v) {
					int k = 0;
					for (auto& [b, w] : skinW[v]) {
						if (w > 0.0f && b < nb && skinToIdx[b] >= 0) {
							S.wts[v][k++] = { static_cast<std::uint16_t>(skinToIdx[b]), w };
						}
					}
				}
			}

			// the painted piece's own skinned shapes, for display over the body
			for (auto& e : entries) {
				if (e.item != a_item || e.skin || !e.geom || e.geom == body) {
					continue;
				}
				auto* ask = e.geom->GetGeometryRuntimeData().skinInstance.get();
				if (!ask || !ask->skinData || !ask->bones || !ask->skinPartition) {
					continue;
				}
				RawShape    ar;
				std::string awhy;
				if (!Capture(e.geom, ask->skinPartition.get(), Role::kReference, ar, awhy)) {
					continue;
				}
				ar.wantWeights = true;
				Mesh am;
				if (!Decode(ar, am, awhy) || am.gidx.size() != am.world.size()) {
					continue;
				}
				AMesh A;
				A.name = e.geom->name.c_str();
				const auto n = am.vertexCount;
				A.bind.assign(n, Vec{});
				A.wts.assign(n, {});
				std::vector<std::uint8_t> seen(n, 0);
				const auto nbA = ask->skinData->GetBoneCount();
				for (std::uint32_t i = 0; i < am.world.size(); ++i) {
					const auto g = am.gidx[i];
					if (g >= n || seen[g]) {
						continue;
					}
					seen[g] = 1;
					A.bind[g] = am.world[i];
					if (i < am.wts.size()) {
						int k = 0;
						for (auto& [b, w] : am.wts[i]) {
							if (w <= 0.0f || b >= nbA) {
								continue;
							}
							// the armor's bone, or its nearest ancestor that moves the body
							std::int32_t idx = -1;
							for (RE::NiAVObject* node = ask->bones[b]; node && idx < 0; node = node->parent) {
								if (auto it = nodeBone.find(node); it != nodeBone.end()) {
									idx = it->second;
								}
							}
							if (idx >= 0) {
								A.wts[g][k++] = { static_cast<std::uint16_t>(idx), w };
							}
						}
					}
				}
				for (auto& t : am.tris) {
					std::array<std::uint32_t, 3> g{ am.gidx[t[0]], am.gidx[t[1]], am.gidx[t[2]] };
					if (g[0] < n && g[1] < n && g[2] < n && g[0] != g[1] && g[1] != g[2] && g[0] != g[2]) {
						A.tris.push_back(g);
					}
				}
				if (!A.tris.empty()) {
					A.pos = A.bind;
					S.armor.push_back(std::move(A));
				}
			}

			// which way the body faces: the toes reach further forward from the ankles than the heels back
			const float h = hi.z - lo.z;
			double      ankleY = 0.0;
			int         ankleN = 0;
			float       footMin = kFar, footMax = -kFar;
			for (std::uint32_t v = 0; v < S.count; ++v) {
				if (!S.has[v]) {
					continue;
				}
				const float rz = (S.bind[v].z - lo.z) / std::max(h, 1.0f);
				if (rz < 0.03f) {
					footMin = std::min(footMin, S.bind[v].y);
					footMax = std::max(footMax, S.bind[v].y);
				} else if (rz > 0.05f && rz < 0.08f) {
					ankleY += S.bind[v].y;
					++ankleN;
				}
			}
			float front = 1.0f;
			if (ankleN > 0 && footMax > footMin) {
				const auto a = static_cast<float>(ankleY / ankleN);
				front = (footMax - a) >= (a - footMin) ? 1.0f : -1.0f;
			}
			S.frontYaw = front > 0.0f ? 0.0f : std::numbers::pi_v<float>;
			S.rightYaw = front > 0.0f ? std::numbers::pi_v<float> * 0.5f : -std::numbers::pi_v<float> * 0.5f;
			SetView(S, S.frontYaw);

			auto k = ResolveKeep(a_item, S.bodyName, S.bodyId);
			if (k.has && k.count == S.count) {
				for (auto v : k.keep) {
					if (v < S.count) {
						S.mask[v] = 1;
					}
				}
			}
			finish(sess, {});
		}

		void Begin(RE::FormID a_actor, const RE::TESForm* a_item, std::vector<std::uint8_t> a_carry)
		{
			if (g_building.exchange(true)) {
				return;
			}
			{
				std::scoped_lock l(lock);
				g_message = I18n::T("Reading the body...");
				g_carry = std::move(a_carry);
			}
			if (g_window) {
				g_window->IsOpen = true;
			}
			SKSE::GetTaskInterface()->AddTask([a_actor, a_item]() { Build(a_actor, a_item); });
		}

		std::vector<std::uint32_t> Painted(const Session& a_s)
		{
			std::vector<std::uint32_t> out;
			for (std::uint32_t v = 0; v < a_s.count; ++v) {
				if (a_s.mask[v]) {
					out.push_back(v);
				}
			}
			return out;
		}

		Basis MakeBasis(const Session& a_s, ImGuiMCP::ImVec2 a_min, ImGuiMCP::ImVec2 a_size)
		{
			Basis       b;
			const float cp = std::cos(a_s.pitch);
			const Vec   off{ std::sin(a_s.yaw) * cp, std::cos(a_s.yaw) * cp, std::sin(a_s.pitch) };
			b.eye = a_s.target + off * a_s.dist;
			b.f = (off * -1.0f).Norm();
			b.r = b.f.Cross(Vec{ 0, 0, 1 }).Norm();
			b.u = b.r.Cross(b.f);
			b.F = 0.5f * a_size.y / std::tan(0.5f * 0.55f);  // ~31 degree view
			b.cx = a_min.x + 0.5f * a_size.x;
			b.cy = a_min.y + 0.5f * a_size.y;
			return b;
		}

		int SelectedBone(const Session& S)
		{
			for (std::size_t i = 0; i < S.bones.size(); ++i) {
				if (S.bones[i].name == g_selBone) {
					return static_cast<int>(i);
				}
			}
			return -1;
		}

		// Gizmo rings of a bone: axis k rotates about the bone's own axis k (as currently posed).
		void Rings(const Session& S, const Basis& b, int a_bone, std::array<std::vector<ImGuiMCP::ImVec2>, 3>& a_out, float& a_screenR)
		{
			const auto& B = S.bones[static_cast<std::size_t>(a_bone)];
			const auto& M = S.boneM[static_cast<std::size_t>(a_bone)];
			const Vec   c = ToVec(M * B.bind.translate);
			RE::NiMatrix3 Rl;
			for (int r = 0; r < 3; ++r) {
				for (int q = 0; q < 3; ++q) {
					Rl.entry[r][q] = r == q ? 1.0f : 0.0f;
				}
			}
			if (auto it = g_pose.find(B.name); it != g_pose.end()) {
				Rl = it->second;
			}
			const RE::NiTransform& parentM = B.parent >= 0 ? S.boneM[static_cast<std::size_t>(B.parent)] : RE::NiTransform{};
			const auto            axes = MulM(MulM(parentM.rotate, PureRot(B.bind)), Rl);
			const float           R = std::max(S.size * 0.07f, 4.0f);
			const float           depth = std::max((c - b.eye).Dot(b.f), 1.0f);
			a_screenR = R * b.F / depth;
			for (int k = 0; k < 3; ++k) {
				const int a = (k + 1) % 3, d = (k + 2) % 3;
				const Vec va{ axes.entry[0][a], axes.entry[1][a], axes.entry[2][a] };
				const Vec vd{ axes.entry[0][d], axes.entry[1][d], axes.entry[2][d] };
				a_out[k].clear();
				for (int i = 0; i <= 48; ++i) {
					const float th = static_cast<float>(i) / 48.0f * 2.0f * std::numbers::pi_v<float>;
					float       x, y;
					if (b.Project(c + va * (R * std::cos(th)) + vd * (R * std::sin(th)), x, y)) {
						a_out[k].push_back({ x, y });
					} else {
						a_out[k].push_back({ -1e6f, -1e6f });
					}
				}
			}
		}

		float SegDist(ImGuiMCP::ImVec2 p, ImGuiMCP::ImVec2 a, ImGuiMCP::ImVec2 c)
		{
			const float vx = c.x - a.x, vy = c.y - a.y;
			const float l2 = vx * vx + vy * vy;
			float       t = l2 > 0.0f ? ((p.x - a.x) * vx + (p.y - a.y) * vy) / l2 : 0.0f;
			t = std::clamp(t, 0.0f, 1.0f);
			const float dx = a.x + vx * t - p.x, dy = a.y + vy * t - p.y;
			return std::sqrt(dx * dx + dy * dy);
		}

		// The painter view: shaded body, brush, bones and camera controls, inside the current window.
		void View(Session& S, ImGuiMCP::ImVec2 a_size)
		{
			using namespace ImGuiMCP;
			if (g_poseReset.exchange(false) || (g_poseActor != S.actor)) {
				ResetPose();
				g_showArmor = false;
				g_poseActor = S.actor;
			}
			auto*      io = GetIO();
			const auto p0 = GetCursorScreenPos();
			a_size.x = std::max(a_size.x, 50.0f);
			a_size.y = std::max(a_size.y, 50.0f);
			InvisibleButton("##paintview", a_size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
			const bool hovered = IsItemHovered();
			const bool active = IsItemActive();
			const auto mouse = GetMousePos();

			// --- camera input
			if (io) {
				const auto d = io->MouseDelta;
				const bool pan = IsMouseDown(2) || (IsMouseDown(1) && io->KeyShift);
				if (active && pan) {
					const float s = S.dist / (0.5f * a_size.y / std::tan(0.5f * 0.55f));
					const Basis b = MakeBasis(S, p0, a_size);
					S.target = S.target + b.r * (-d.x * s) + b.u * (d.y * s);
				} else if (active && IsMouseDown(1)) {
					S.yaw -= d.x * 0.01f;
					S.pitch = std::clamp(S.pitch + d.y * 0.01f, -1.5f, 1.5f);
				}
				if (hovered && io->MouseWheel != 0.0f) {
					S.dist = std::clamp(S.dist * std::pow(0.88f, io->MouseWheel), S.size * 0.15f, S.size * 6.0f);
				}
			}

			ApplyPose(S);
			const Basis b = MakeBasis(S, p0, a_size);
			const float nearZ = 1.0f;
			S.vz.resize(S.count);
			S.sx.resize(S.count);
			S.sy.resize(S.count);
			for (std::uint32_t v = 0; v < S.count; ++v) {
				const auto  q = S.pos[v] - b.eye;
				S.vz[v] = q.Dot(b.f);
				const float z = std::max(S.vz[v], nearZ);
				S.sx[v] = b.cx + q.Dot(b.r) / z * b.F;
				S.sy[v] = b.cy - q.Dot(b.u) / z * b.F;
			}
			if (g_showArmor) {
				for (auto& A : S.armor) {
					const auto n = A.pos.size();
					A.vz.resize(n);
					A.sx.resize(n);
					A.sy.resize(n);
					for (std::size_t v = 0; v < n; ++v) {
						const auto  q = A.pos[v] - b.eye;
						A.vz[v] = q.Dot(b.f);
						const float z = std::max(A.vz[v], nearZ);
						A.sx[v] = b.cx + q.Dot(b.r) / z * b.F;
						A.sy[v] = b.cy - q.Dot(b.u) / z * b.F;
					}
				}
			}
			// --- shown triangles, far to near (redone only when the view changes)
			const float key[11] = { S.yaw, S.pitch, S.dist, S.target.x, S.target.y, S.target.z, a_size.x, a_size.y, g_showCulled ? 1.0f : 0.0f,
				static_cast<float>(S.poseApplied & 0xFFFFFF), g_showArmor ? 1.0f : 0.0f };
			if (S.order.empty() || std::memcmp(key, S.sortKey, sizeof(key)) != 0) {
				std::memcpy(S.sortKey, key, sizeof(key));
				std::vector<std::pair<float, std::uint32_t>> d;
				d.reserve(S.tris.size());
				for (std::uint32_t i = 0; i < S.tris.size(); ++i) {
					const auto& t = S.tris[i];
					if (!g_showCulled && S.triCulled[i]) {
						continue;
					}
					if (S.vz[t[0]] < nearZ || S.vz[t[1]] < nearZ || S.vz[t[2]] < nearZ) {
						continue;
					}
					if (S.fn[i].Dot(S.pos[t[0]] - b.eye) >= 0.0f) {
						continue;  // facing away
					}
					d.push_back({ S.vz[t[0]] + S.vz[t[1]] + S.vz[t[2]], i });
				}
				S.order.clear();
				S.draw.clear();
				for (auto& e : d) {
					S.order.push_back(e.second);
					S.draw.push_back({ e.first, 0, e.second });
				}
				if (g_showArmor) {
					for (std::uint32_t m = 0; m < S.armor.size(); ++m) {
						auto& A = S.armor[m];
						for (std::uint32_t i = 0; i < A.tris.size(); ++i) {
							const auto& t = A.tris[i];
							if (A.vz[t[0]] < nearZ || A.vz[t[1]] < nearZ || A.vz[t[2]] < nearZ) {
								continue;
							}
							S.draw.push_back({ A.vz[t[0]] + A.vz[t[1]] + A.vz[t[2]], m + 1, i });  // both sides
						}
					}
				}
				std::sort(S.draw.begin(), S.draw.end(), [](auto& a, auto& c) { return a.depth > c.depth; });
			}

			// --- bones and gizmo (pose mode)
			const bool pressed = hovered && IsMouseClicked(0);
			std::vector<ImVec2> joint(S.bones.size(), ImVec2{ -1e6f, -1e6f });
			int                 sel = g_posing ? SelectedBone(S) : -1;
			std::array<std::vector<ImVec2>, 3> rings;
			float                              ringR = 0.0f;
			int                                hoverAxis = -1, hoverBone = -1;
			if (g_posing) {
				for (std::size_t i = 0; i < S.bones.size(); ++i) {
					float x, y;
					if (b.Project(ToVec(S.boneM[i] * S.bones[i].bind.translate), x, y)) {
						joint[i] = { x, y };
					}
				}
				if (sel >= 0) {
					Rings(S, b, sel, rings, ringR);
					float best = 7.0f;
					for (int k = 0; k < 3; ++k) {
						for (std::size_t i = 0; i + 1 < rings[k].size(); ++i) {
							const float dd = SegDist(mouse, rings[k][i], rings[k][i + 1]);
							if (dd < best) {
								best = dd;
								hoverAxis = k;
							}
						}
					}
				}
				float best = 8.0f;
				for (std::size_t i = 0; i < joint.size(); ++i) {
					const float dx = joint[i].x - mouse.x, dy = joint[i].y - mouse.y;
					const float dd = std::sqrt(dx * dx + dy * dy);
					if (dd < best) {
						best = dd;
						hoverBone = static_cast<int>(i);
					}
				}
				if (pressed && hoverAxis >= 0 && S.dragAxis < 0) {
					S.dragAxis = hoverAxis;
					// tangent of the ring where it was grabbed, in the direction of positive rotation
					auto&  rg = rings[hoverAxis];
					float  bestD = 1e9f;
					float  circ = 0.0f;
					ImVec2 tan{ 1, 0 };
					for (std::size_t i = 0; i + 1 < rg.size(); ++i) {
						const float sx = rg[i + 1].x - rg[i].x, sy = rg[i + 1].y - rg[i].y;
						const float len = std::sqrt(sx * sx + sy * sy);
						if (len < 1e5f) {
							circ += len;
						}
						const float dd = SegDist(mouse, rg[i], rg[i + 1]);
						if (dd < bestD && len > 1e-3f) {
							bestD = dd;
							tan = { sx / len, sy / len };
						}
					}
					S.dragTangent = tan;
					S.dragCircum = std::max(circ, 20.0f);
				} else if (pressed && hoverBone >= 0) {
					g_selBone = S.bones[static_cast<std::size_t>(hoverBone)].name;
					sel = hoverBone;
					S.noPaintUntilUp = true;
				}
			}
			if (S.dragAxis >= 0) {
				if (IsMouseDown(0) && sel >= 0 && io) {
					const float delta = (io->MouseDelta.x * S.dragTangent.x + io->MouseDelta.y * S.dragTangent.y) * 2.0f *
					                    std::numbers::pi_v<float> / S.dragCircum;
					if (delta != 0.0f) {
						auto&       name = S.bones[static_cast<std::size_t>(sel)].name;
						auto        it = g_pose.find(name);
						RE::NiMatrix3 cur;
						if (it != g_pose.end()) {
							cur = it->second;
						} else {
							cur = AxisAngle(0, 0.0f);
						}
						g_pose[name] = MulM(cur, AxisAngle(S.dragAxis, delta));
						++g_poseVersion;
					}
				} else {
					S.dragAxis = -1;
				}
			}
			if (!IsMouseDown(0)) {
				S.noPaintUntilUp = false;
			}
			const bool poseBusy = S.dragAxis >= 0 || S.noPaintUntilUp || (g_posing && (hoverAxis >= 0 || hoverBone >= 0) && !S.stroke);

			// --- brush: nearest shown surface point under the mouse
			bool  hit = false;
			Vec   hitW, hitN;
			float hitZ = 0.0f;
			if (hovered && !IsMouseDown(1) && !IsMouseDown(2) && !poseBusy) {
				const Vec dir = (b.f + b.r * ((mouse.x - b.cx) / b.F) + b.u * (-(mouse.y - b.cy) / b.F)).Norm();
				float     best = kFar;
				for (auto i : S.order) {
					const auto& t = S.tris[i];
					const Vec   e1 = S.pos[t[1]] - S.pos[t[0]], e2 = S.pos[t[2]] - S.pos[t[0]];
					const Vec   pv = dir.Cross(e2);
					const float det = e1.Dot(pv);
					if (std::fabs(det) < 1e-9f) {
						continue;
					}
					const float inv = 1.0f / det;
					const Vec   tv = b.eye - S.pos[t[0]];
					const float uu = tv.Dot(pv) * inv;
					if (uu < 0.0f || uu > 1.0f) {
						continue;
					}
					const Vec   qv = tv.Cross(e1);
					const float vv = dir.Dot(qv) * inv;
					if (vv < 0.0f || uu + vv > 1.0f) {
						continue;
					}
					const float tt = e2.Dot(qv) * inv;
					if (tt > 0.0f && tt < best) {
						best = tt;
						hitN = S.fn[i];
					}
				}
				if (best < kFar) {
					hit = true;
					hitW = b.eye + dir * best;
					hitZ = (hitW - b.eye).Dot(b.f);
				}
			}
			// a click on empty space (no ring, joint or body under it) lets go of the selected bone
			if (g_posing && pressed && S.dragAxis < 0 && hoverAxis < 0 && hoverBone < 0 && !hit && !IsMouseDown(1) && !IsMouseDown(2)) {
				g_selBone.clear();
				sel = -1;
				S.noPaintUntilUp = true;
			}
			S.brush.assign(S.count, 0);
			if (hit) {
				const float r2 = g_brush * g_brush;
				for (std::uint32_t v = 0; v < S.count; ++v) {
					if (S.has[v]) {
						const auto dv = S.pos[v] - hitW;
						if (dv.Dot(dv) <= r2 && S.nrm[v].Dot(hitN) > 0.0f) {
							S.brush[v] = 1;
						}
					}
				}
				if (g_mirror) {
					for (std::uint32_t v = 0; v < S.count; ++v) {
						if (S.brush[v] == 1 && S.mirror[v] >= 0) {
							auto& o = S.brush[static_cast<std::size_t>(S.mirror[v])];
							if (!o) {
								o = 2;
							}
						}
					}
				}
			}
			// --- painting with the left button (Shift reverses paint / erase)
			const bool paintDown = active && IsMouseDown(0) && !IsMouseDown(1) && !IsMouseDown(2) && S.dragAxis < 0 && !S.noPaintUntilUp &&
			                       (S.stroke || !poseBusy);
			if (paintDown && !S.stroke) {
				S.stroke = true;
				S.undo.push_back(S.mask);
				if (S.undo.size() > 30) {
					S.undo.erase(S.undo.begin());
				}
			} else if (!paintDown) {
				S.stroke = false;
			}
			const bool erase = g_erase != (io && io->KeyShift);
			if (paintDown && hit) {
				for (std::uint32_t v = 0; v < S.count; ++v) {
					if (S.brush[v] && S.mask[v] != (erase ? 0 : 1)) {
						S.mask[v] = erase ? 0 : 1;
						S.dirty = true;
					}
				}
			}

			// --- draw
			auto* dl = GetWindowDrawList();
			if (!dl) {
				return;
			}
			const ImVec2 p1{ p0.x + a_size.x, p0.y + a_size.y };
			ImDrawListManager::PushClipRect(dl, p0, p1, true);
			ImDrawListManager::AddRectFilled(dl, p0, p1, IM_COL32(34, 36, 42, 255), 0.0f, 0);
			const bool fill = g_display != 2;
			const bool wire = g_display != 0;
			const Vec  light = (b.f * -1.0f + b.u * 0.35f + b.r * -0.25f).Norm();
			auto       vcol = [&](std::uint32_t v, bool a_culled) -> ImU32 {
                const float l = std::max(0.0f, S.nrm[v].Dot(light));
                const float s = fill ? 0.28f + 0.72f * l : 1.0f;
                int         r, g, bl;
                if (fill) {
                    if (S.mask[v]) {
                        r = 70, g = 205, bl = 105;
                    } else if (a_culled) {
                        r = 205, g = 110, bl = 170;  // hidden by the fix
                    } else {
                        r = 200, g = 186, bl = 172;
                    }
                } else {
                    if (S.mask[v]) {
                        r = 30, g = 80, bl = 45;
                    } else if (a_culled) {
                        r = 75, g = 35, bl = 62;
                    } else {
                        r = 38, g = 40, bl = 47;
                    }
                }
                if (S.brush[v]) {
                    if (erase) {
                        r = (r + 255) / 2, g = (g + 80) / 2, bl = (bl + 80) / 2;
                    } else {
                        r = (r + 255) / 2, g = (g + 235) / 2, bl = (bl + 110) / 2;
                    }
                }
                return Shade(r, g, bl, s);
			};
			const ImU32 edgeSolid = IM_COL32(15, 15, 18, 120);
			auto        edgeCol = [&](std::uint32_t a, std::uint32_t c, bool a_culled) -> ImU32 {
                if (fill) {
                    return edgeSolid;
                }
                if (S.mask[a] && S.mask[c]) {
                    return IM_COL32(90, 230, 130, 230);
                }
                if (a_culled) {
                    return IM_COL32(220, 120, 190, 210);
                }
                return IM_COL32(150, 165, 185, 200);
			};
			const ImVec2 uv = dl->_Data ? dl->_Data->TexUvWhitePixel : ImVec2{ 0, 0 };
			auto         vtx = [&](float x, float y, ImU32 c) {
                dl->_VtxWritePtr->pos = ImVec2{ x, y };
                dl->_VtxWritePtr->uv = uv;
                dl->_VtxWritePtr->col = c;
                dl->_VtxWritePtr++;
			};
			const int         perVtx = 3 + (wire ? 12 : 0);
			const int         perIdx = 3 + (wire ? 18 : 0);
			const std::size_t chunk = 1024;
			const int   armorA = static_cast<int>(std::clamp(g_armorAlpha, 0.05f, 1.0f) * 255.0f);
			for (std::size_t s0 = 0; s0 < S.draw.size(); s0 += chunk) {
				const auto n = std::min(chunk, S.draw.size() - s0);
				ImDrawListManager::PrimReserve(dl, static_cast<int>(n) * perIdx, static_cast<int>(n) * perVtx);
				for (std::size_t k = 0; k < n; ++k) {
					const auto&  dt = S.draw[s0 + k];
					const AMesh* A = dt.mesh ? &S.armor[dt.mesh - 1] : nullptr;
					const auto&  t = A ? A->tris[dt.tri] : S.tris[dt.tri];
					const bool   cu = !A && S.triCulled[dt.tri] != 0;
					const auto&  SX = A ? A->sx : S.sx;
					const auto&  SY = A ? A->sy : S.sy;
					auto         cur = dl->_VtxCurrentIdx;
					for (int j = 0; j < 3; ++j) {
						*dl->_IdxWritePtr++ = static_cast<ImDrawIdx>(cur + j);
						ImU32 c;
						if (A) {
							const float l = std::fabs(A->nrm[t[j]].Dot(light));
							c = Shade(150, 165, 192, 0.3f + 0.7f * l, armorA);
						} else {
							c = vcol(t[j], cu);
						}
						vtx(SX[t[j]], SY[t[j]], c);
					}
					cur += 3;
					if (wire) {
						for (int j = 0; j < 3; ++j) {
							const auto  a = t[j], c = t[(j + 1) % 3];
							const float ax = SX[a], ay = SY[a], cx = SX[c], cy = SY[c];
							float       nx = cy - ay, ny = ax - cx;
							const float len = std::sqrt(nx * nx + ny * ny);
							if (len > 1e-4f) {
								nx *= 0.5f / len;
								ny *= 0.5f / len;
							}
							const ImU32 col = A ? IM_COL32(210, 220, 240, std::min(255, armorA + 40)) : edgeCol(a, c, cu);
							vtx(ax + nx, ay + ny, col);
							vtx(cx + nx, cy + ny, col);
							vtx(cx - nx, cy - ny, col);
							vtx(ax - nx, ay - ny, col);
							const ImDrawIdx q[6] = { 0, 1, 2, 0, 2, 3 };
							for (auto o : q) {
								*dl->_IdxWritePtr++ = static_cast<ImDrawIdx>(cur + o);
							}
							cur += 4;
						}
					}
					dl->_VtxCurrentIdx = cur;
				}
			}
			if (hit) {
				const float z = std::max(hitZ, nearZ);
				const float rs = g_brush * b.F / z;
				const float hx = b.cx + (hitW - b.eye).Dot(b.r) / z * b.F;
				const float hy = b.cy - (hitW - b.eye).Dot(b.u) / z * b.F;
				ImDrawListManager::AddCircle(dl, ImVec2{ hx, hy }, rs, erase ? IM_COL32(255, 90, 90, 230) : IM_COL32(255, 240, 120, 230), 40, 1.5f);
			}
			if (g_posing) {
				for (std::size_t i = 0; i < S.bones.size(); ++i) {
					const int pa = S.bones[i].parent;
					if (pa >= 0 && joint[i].x > -1e5f && joint[static_cast<std::size_t>(pa)].x > -1e5f) {
						ImDrawListManager::AddLine(dl, joint[static_cast<std::size_t>(pa)], joint[i], IM_COL32(120, 200, 255, 200), 2.0f);
					}
				}
				for (std::size_t i = 0; i < S.bones.size(); ++i) {
					if (joint[i].x < -1e5f) {
						continue;
					}
					const bool  isSel = static_cast<int>(i) == sel;
					const bool  isHov = static_cast<int>(i) == hoverBone;
					const ImU32 c = isSel ? IM_COL32(255, 170, 40, 255) : isHov ? IM_COL32(255, 255, 255, 255) : IM_COL32(120, 200, 255, 230);
					ImDrawListManager::AddCircleFilled(dl, joint[i], isSel ? 5.0f : 3.5f, c, 12);
				}
				if (sel >= 0) {
					const ImU32 cols[3] = { IM_COL32(235, 70, 70, 255), IM_COL32(80, 220, 90, 255), IM_COL32(80, 130, 255, 255) };
					for (int k = 0; k < 3; ++k) {
						const bool  hot = k == hoverAxis || k == S.dragAxis;
						const float th = hot ? 3.5f : 2.0f;
						for (std::size_t i = 0; i + 1 < rings[k].size(); ++i) {
							if (rings[k][i].x > -1e5f && rings[k][i + 1].x > -1e5f) {
								ImDrawListManager::AddLine(dl, rings[k][i], rings[k][i + 1], hot ? IM_COL32(255, 240, 120, 255) : cols[k], th);
							}
						}
					}
					const auto  nm = S.bones[static_cast<std::size_t>(sel)].name;
					ImDrawListManager::AddText(dl, ImVec2{ joint[static_cast<std::size_t>(sel)].x + 8.0f, joint[static_cast<std::size_t>(sel)].y - 18.0f },
						IM_COL32(255, 220, 150, 255), nm.c_str());
				} else if (hoverBone >= 0) {
					const auto nm = S.bones[static_cast<std::size_t>(hoverBone)].name;
					ImDrawListManager::AddText(dl, ImVec2{ joint[static_cast<std::size_t>(hoverBone)].x + 8.0f, joint[static_cast<std::size_t>(hoverBone)].y - 18.0f },
						IM_COL32(255, 255, 255, 230), nm.c_str());
				}
			}
			ImDrawListManager::PopClipRect(dl);
		}

		// The painter window (render thread, registered with the menu framework).
		void __stdcall Window()
		{
			using namespace ImGuiMCP;
			std::string msg;
			{
				std::scoped_lock l(lock);
				if (g_pending) {
					g_session = std::move(g_pending);
				}
				msg = g_message;
			}
			SetNextWindowSize(ImVec2{ 720.0f, 900.0f }, ImGuiCond_FirstUseEver);
			SetNextWindowSizeConstraints(ImVec2{ 460.0f, 460.0f }, ImVec2{ 10000.0f, 10000.0f });
			bool open = true;
			if (ImGuiMCP::Begin(I18n::L("Keep-visible mask painter###DCFMaskPainter").c_str(), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
				// stay above the menu (but not above an open drop-down list)
				if (!IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
					if (auto* w = GetCurrentWindow()) {
						BringWindowToDisplayFront(w);
					}
				}
				if (!g_session) {
					TextWrapped("%s", msg.empty() ? I18n::T("Nothing to paint.") : msg.c_str());
					if (!g_building && Button(I18n::L("Close").c_str())) {
						open = false;
					}
				} else {
					auto& S = *g_session;
					Text("%s", I18n::F("Armor: {}", S.armorName).c_str());
					Text("%s", I18n::F("Body: {}  ({} vertices, {} triangles)", S.bodyName, S.bodyId.count, S.bodyId.tris).c_str());
					if (IsItemHovered()) {
						SetTooltip("%s", I18n::T("Masks are kept per body shape name and per body build: bodies sharing a name\n"
								   "(BaseShape for CBBE and BHUNP, UBE and UBE Necoco...) each keep their own mask."));
					}
					int er = g_erase ? 1 : 0;
					if (RadioButton(I18n::L("Paint").c_str(), &er, 0)) {
						g_erase = false;
					}
					SameLine();
					if (RadioButton(I18n::L("Erase").c_str(), &er, 1)) {
						g_erase = true;
					}
					SameLine();
					SetNextItemWidth(160.0f);
					SliderFloat(I18n::L("Brush size").c_str(), &g_brush, 0.5f, 15.0f, "%.1f");
					SameLine();
					Checkbox(I18n::L("Mirror").c_str(), &g_mirror);
					if (IsItemHovered()) {
						SetTooltip("%s", I18n::T("Also paint the same spot on the other side of the body."));
					}
					const char* modes[] = { I18n::T("Solid"), I18n::T("Solid + wireframe"), I18n::T("Wireframe") };
					SetNextItemWidth(170.0f);
					Combo(I18n::L("Display").c_str(), &g_display, modes, 3);
					SameLine();
					if (Button(I18n::L("Front").c_str())) {
						SetView(S, S.frontYaw);
					}
					SameLine();
					if (Button(I18n::L("Back").c_str())) {
						SetView(S, S.frontYaw + std::numbers::pi_v<float>);
					}
					SameLine();
					if (Button(I18n::L("Left").c_str())) {
						SetView(S, S.rightYaw + std::numbers::pi_v<float>);
					}
					SameLine();
					if (Button(I18n::L("Right").c_str())) {
						SetView(S, S.rightYaw);
					}
					const std::string culledLabel = I18n::F("Show hidden (culled) body parts ({} triangles)", S.culledCount) + "###showculled";
					Checkbox(culledLabel.c_str(), &g_showCulled);
					if (IsItemHovered()) {
						SetTooltip("%s", I18n::T("Off: the body as it is shown in game, with the parts the fix hides left out.\n"
								   "On: the whole body; parts the fix hides are tinted pink.\n"
								   "This is the state when the body was read - use Re-read body after changes."));
					}
					if (S.armor.empty()) {
						BeginDisabled();
					}
					Checkbox(I18n::L("Show armor").c_str(), &g_showArmor);
					if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
						SetTooltip("%s", S.armor.empty() ? I18n::T("This piece has no skinned shapes to show.") :
						                                   I18n::T("Show this armor piece's shapes over the body (display only, never saved).\n"
						                                           "Painting still goes on the body underneath."));
					}
					if (S.armor.empty()) {
						EndDisabled();
					}
					if (g_showArmor && !S.armor.empty()) {
						SameLine();
						SetNextItemWidth(140.0f);
						SliderFloat(I18n::L("Armor opacity").c_str(), &g_armorAlpha, 0.05f, 1.0f, "%.2f");
					}
					// posing
					Checkbox(I18n::L("Pose").c_str(), &g_posing);
					if (IsItemHovered()) {
						SetTooltip("%s", I18n::T("Show the body's bones. Click a bone, then drag a ring to turn it.\n"
								   "The pose stays until Reset Pose, another save is loaded or another actor is picked."));
					}
					if (g_posing) {
						SameLine();
						const int   sel = SelectedBone(S);
						SetNextItemWidth(220.0f);
						if (BeginCombo(I18n::L("Bone").c_str(), sel >= 0 ? S.bones[static_cast<std::size_t>(sel)].name.c_str() : I18n::T("(click a bone)"))) {
							for (std::size_t i = 0; i < S.bones.size(); ++i) {
								const std::string label = std::string(static_cast<std::size_t>(S.bones[i].depth) * 2, ' ') + S.bones[i].name;
								PushID(static_cast<int>(i));
								if (Selectable(label.c_str(), static_cast<int>(i) == sel)) {
									g_selBone = S.bones[i].name;
								}
								PopID();
							}
							EndCombo();
						}
						SameLine();
						if (sel < 0) {
							BeginDisabled();
						}
						if (Button(I18n::L("Reset bone").c_str()) && sel >= 0) {
							g_pose.erase(S.bones[static_cast<std::size_t>(sel)].name);
							++g_poseVersion;
						}
						if (sel < 0) {
							EndDisabled();
						}
						SameLine();
						if (Button(I18n::L("Reset Pose").c_str())) {
							ResetPose();
						}
					}

					const float footer = GetFrameHeightWithSpacing() * 2.0f + GetTextLineHeightWithSpacing();
					auto        avail = GetContentRegionAvail();
					View(S, ImVec2{ avail.x, avail.y - footer });

					const auto painted = Painted(S);
					Text("%s", I18n::F("{} points painted", painted.size()).c_str());
					SameLine();
					if (S.undo.empty()) {
						BeginDisabled();
					}
					if (Button(I18n::L("Undo").c_str())) {
						S.mask = S.undo.back();
						S.undo.pop_back();
						S.dirty = true;
					}
					if (S.undo.empty()) {
						EndDisabled();
					}
					SameLine();
					if (Button(I18n::L("Clear all").c_str())) {
						S.undo.push_back(S.mask);
						std::fill(S.mask.begin(), S.mask.end(), 0);
						S.dirty = true;
					}
					SameLine();
					if (Button(I18n::L("Re-read body").c_str())) {
						auto carry = S.mask;
						auto actor = S.actor;
						auto item = S.item;
						g_session.reset();
						Begin(actor, item, std::move(carry));
					}
					if (IsItemHovered()) {
						SetTooltip("%s", I18n::T("Read the body again (after its sliders, morphs or culling changed). Painting is kept."));
					}
					if (g_session) {
						if (Button(I18n::L("Save mask").c_str())) {
							SetKeep(S.item, S.bodyName, S.bodyId, painted);
							g_session.reset();
							open = false;
							SKSE::GetTaskInterface()->AddTask([]() { ApplyModeChange(); });
						}
						SameLine();
						if (Button(I18n::L("Cancel").c_str())) {
							g_session.reset();
							open = false;
						}
						SameLine();
						TextDisabled("%s", I18n::T("Left drag: paint (Shift: erase)   Right drag: turn   Middle / Shift+right drag: move   Wheel: zoom"));
					}
					if (g_session && GetIO() && GetIO()->KeyCtrl && IsKeyPressed(ImGuiKey_Z, false) && !g_session->undo.empty()) {
						g_session->mask = g_session->undo.back();
						g_session->undo.pop_back();
					}
				}
			}
			ImGuiMCP::End();
			if (!open) {
				g_session.reset();
				{
					std::scoped_lock l(lock);
					g_message.clear();
				}
				if (g_window) {
					g_window->IsOpen = false;
				}
			}
		}
	}
}
