#pragma once
// Small geometry helpers: vectors, 3x3 matrices, half floats, triangle tests.

namespace DCF
{

	// ---------------------------------------------------------------- math helpers

	float HalfToFloat(std::uint16_t h);

	std::uint16_t FloatToHalf(float f);

	struct Vec
	{
		float x = 0, y = 0, z = 0;
		Vec() = default;
		Vec(float a, float b, float c) :
			x(a), y(b), z(c) {}
		Vec operator+(const Vec& o) const { return { x + o.x, y + o.y, z + o.z }; }
		Vec operator-(const Vec& o) const { return { x - o.x, y - o.y, z - o.z }; }
		Vec operator*(float s) const { return { x * s, y * s, z * s }; }
		Vec& operator+=(const Vec& o)
		{
			x += o.x;
			y += o.y;
			z += o.z;
			return *this;
		}
		float Dot(const Vec& o) const { return x * o.x + y * o.y + z * o.z; }
		Vec   Cross(const Vec& o) const { return { y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x }; }
		float Len() const { return std::sqrt(Dot(*this)); }
		Vec   Norm() const
		{
			const float l = Len();
			return l > 1e-8f ? *this * (1.0f / l) : Vec{};
		}
	};

	struct Mat3
	{
		float m[3][3]{};
		Vec   Mul(const Vec& v) const
		{
			return { m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z,
				m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
				m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z };
		}
		bool Inverse(Mat3& out) const
		{
			const float a = m[0][0], b = m[0][1], c = m[0][2];
			const float d = m[1][0], e = m[1][1], f = m[1][2];
			const float g = m[2][0], h = m[2][1], i = m[2][2];
			const float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
			const float det = a * A + b * B + c * C;
			if (std::fabs(det) < 1e-10f) {
				return false;
			}
			const float inv = 1.0f / det;
			out.m[0][0] = A * inv;
			out.m[0][1] = -(b * i - c * h) * inv;
			out.m[0][2] = (b * f - c * e) * inv;
			out.m[1][0] = B * inv;
			out.m[1][1] = (a * i - c * g) * inv;
			out.m[1][2] = -(a * f - c * d) * inv;
			out.m[2][0] = C * inv;
			out.m[2][1] = -(a * h - b * g) * inv;
			out.m[2][2] = (a * e - b * d) * inv;
			return true;
		}
	};

	// Closest point on triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
	Vec ClosestOnTri(const Vec& p, const Vec& a, const Vec& b, const Vec& c);

	// Segment p0->p1 against triangle (Moller-Trumbore), both faces.
	// Where along p0 -> p1 (0..1) the segment crosses the triangle; negative when it does not.
	float SegmentHitT(const Vec& p0, const Vec& p1, const Vec& a, const Vec& b, const Vec& c);

	bool SegmentHitsTri(const Vec& p0, const Vec& p1, const Vec& a, const Vec& b, const Vec& c);
}
