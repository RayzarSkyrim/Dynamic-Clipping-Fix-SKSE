#pragma once
// Keep-visible mask painter window: body view, brush, posing, armor overlay.

namespace DCF
{

	namespace Paint
	{

		struct PBone
		{
			std::string     name;
			int             parent = -1;  // index into bones, nearest weighted ancestor
			int             depth = 0;
			RE::NiTransform bind;         // bone frame in bind space
		};

		// One skinned shape of the painted armor piece, shown over the body (display only).
		struct AMesh
		{
			std::string                               name;
			std::vector<Vec>                          bind, pos, nrm;
			std::vector<std::array<std::uint32_t, 3>> tris;
			std::vector<std::array<std::pair<std::uint16_t, float>, 4>> wts;  // index into Session::bones
			std::vector<float>                        vz, sx, sy;
		};

		struct DrawTri
		{
			float         depth;
			std::uint32_t mesh;  // 0 body, n armor shape n-1
			std::uint32_t tri;
		};

		// A body read in its default (bind) pose, drawn in its own window with a software camera.
		struct Session
		{
			RE::FormID                 actor = 0;
			const RE::TESForm*         item = nullptr;
			std::string                armorName;
			std::string                bodyName;   // masks are kept per body shape name
			BodyId                     bodyId;     // ... and per body build
			std::uint32_t              count = 0;  // body vertex count
			std::vector<Vec>           bind;       // per body vertex number, bind pose
			std::vector<Vec>           pos;        // shown positions (bind or posed)
			std::vector<Vec>           nrm;        // outward vertex normals of pos
			std::vector<std::uint8_t>  has;        // vertex number exists in the shape
			std::vector<std::uint8_t>  mask;       // painted
			std::vector<std::int32_t>  mirror;     // vertex on the other side of the body, or -1
			std::vector<std::array<std::uint32_t, 3>> tris;  // body vertex numbers
			std::vector<std::uint8_t>  triCulled;  // hidden by the fix when the body was read
			std::uint32_t              culledCount = 0;
			std::vector<Vec>           fn;         // outward face normals of pos
			float                      wind = 1.0f;
			std::vector<std::array<std::pair<std::uint16_t, float>, 4>> wts;  // per vertex: index into bones
			std::vector<PBone>         bones;      // parents before children
			std::vector<RE::NiTransform> boneM;    // current pose transform of each bone (bind space)
			std::uint64_t              poseApplied = ~0ull;
			Vec                        center;
			float                      size = 100.0f;
			float                      frontYaw = 0.0f;
			float                      rightYaw = 0.0f;
			// camera
			float yaw = 0.0f, pitch = 0.1f, dist = 250.0f;
			Vec   target;
			// per frame
			std::vector<float>         vz, sx, sy;
			std::vector<std::uint32_t> order;  // shown front-facing body triangles (brush picking)
			std::vector<DrawTri>       draw;   // body and armor triangles, far to near
			std::vector<AMesh>         armor;  // the painted piece's skinned shapes
			float                      sortKey[11]{};
			std::vector<std::uint8_t>  brush;
			std::vector<std::vector<std::uint8_t>> undo;
			bool                       stroke = false;
			bool                       noPaintUntilUp = false;  // the press selected a bone
			int                        dragAxis = -1;
			ImGuiMCP::ImVec2           dragTangent{ 1, 0 };
			float                      dragCircum = 1.0f;
			bool                       dirty = false;
		};

		extern std::mutex               lock;
		extern std::shared_ptr<Session> g_pending;
		extern std::string              g_message;
		extern std::vector<std::uint8_t> g_carry;
		extern std::shared_ptr<Session> g_session;
		extern std::atomic<bool>        g_building;
		extern SKSEMenuFramework::Model::WindowInterface* g_window;
		extern float                    g_brush;
		extern bool                     g_erase;
		extern bool                     g_mirror;
		extern int                      g_display;
		extern bool                     g_showCulled;
		extern bool                     g_showArmor;
		extern float                    g_armorAlpha;

		// pose: render thread only; kept until Reset Pose, another save, or another actor
		extern bool                                    g_posing;
		extern std::map<std::string, RE::NiMatrix3>    g_pose;
		extern RE::FormID                              g_poseActor;
		extern std::uint64_t                           g_poseVersion;
		extern std::string                             g_selBone;
		extern std::atomic<bool>                       g_poseReset;

		void ResetPose();

		RE::NiMatrix3 AxisAngle(int a_axis, float a_angle);

		RE::NiMatrix3 MulM(const RE::NiMatrix3& a, const RE::NiMatrix3& b);

		RE::NiMatrix3 TransM(const RE::NiMatrix3& a);

		inline Vec ToVec(const RE::NiPoint3& p) { return { p.x, p.y, p.z }; }
		inline RE::NiPoint3 ToNi(const Vec& p) { return { p.x, p.y, p.z }; }

		// Rotation part of a bone frame without its scale.
		RE::NiMatrix3 PureRot(const RE::NiTransform& a_t);

		void Normals(Session& S);

		// Shown positions: the bind pose, or the bind pose skinned with the user's bone rotations.
		void ApplyPose(Session& S);

		void SetView(Session& a_s, float a_yaw);

		// main thread
		void Build(RE::FormID a_actor, const RE::TESForm* a_item);

		void Begin(RE::FormID a_actor, const RE::TESForm* a_item, std::vector<std::uint8_t> a_carry = {});

		std::vector<std::uint32_t> Painted(const Session& a_s);

		struct Basis
		{
			Vec   eye, r, u, f;
			float F = 1.0f, cx = 0.0f, cy = 0.0f;
			bool  Project(const Vec& a_p, float& a_x, float& a_y) const
			{
				const auto  q = a_p - eye;
				const float z = q.Dot(f);
				if (z < 1.0f) {
					return false;
				}
				a_x = cx + q.Dot(r) / z * F;
				a_y = cy - q.Dot(u) / z * F;
				return true;
			}
		};

		Basis MakeBasis(const Session& a_s, ImGuiMCP::ImVec2 a_min, ImGuiMCP::ImVec2 a_size);

		inline ImGuiMCP::ImU32 Shade(int a_r, int a_g, int a_b, float a_s, int a_a = 255)
		{
			auto c = [&](int v) { return static_cast<int>(std::clamp(v * a_s, 0.0f, 255.0f)); };
			return IM_COL32(c(a_r), c(a_g), c(a_b), a_a);
		}

		int SelectedBone(const Session& S);

		// Gizmo rings of a bone: axis k rotates about the bone's own axis k (as currently posed).
		void Rings(const Session& S, const Basis& b, int a_bone, std::array<std::vector<ImGuiMCP::ImVec2>, 3>& a_out, float& a_screenR);

		float SegDist(ImGuiMCP::ImVec2 p, ImGuiMCP::ImVec2 a, ImGuiMCP::ImVec2 c);

		// The painter view: shaded body, brush, bones and camera controls, inside the current window.
		void View(Session& S, ImGuiMCP::ImVec2 a_size);

		// The painter window (render thread, registered with the menu framework).
		void __stdcall Window();
	}
}
