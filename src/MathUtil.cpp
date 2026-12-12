// Small geometry helpers: vectors, 3x3 matrices, half floats, triangle tests.
#include "PCH.h"
#include "DCF.h"

namespace DCF
{

	// ---------------------------------------------------------------- math helpers

	float HalfToFloat(std::uint16_t h)
	{
		const std::uint32_t sign = (h >> 15) & 1u;
		std::uint32_t       exp = (h >> 10) & 0x1Fu;
		std::uint32_t       man = h & 0x3FFu;
		std::uint32_t       bits;
		if (exp == 0) {
			if (man == 0) {
				bits = sign << 31;
			} else {
				exp = 127 - 15 + 1;
				while ((man & 0x400u) == 0) {
					man <<= 1;
					--exp;
				}
				man &= 0x3FFu;
				bits = (sign << 31) | (exp << 23) | (man << 13);
			}
		} else if (exp == 31) {
			bits = (sign << 31) | 0x7F800000u | (man << 13);
		} else {
			bits = (sign << 31) | ((exp - 15 + 127) << 23) | (man << 13);
		}
		float f;
		std::memcpy(&f, &bits, 4);
		return f;
	}

	std::uint16_t FloatToHalf(float f)
	{
		std::uint32_t x;
		std::memcpy(&x, &f, 4);
		const std::uint32_t sign = (x >> 16) & 0x8000u;
		const std::int32_t  exp = static_cast<std::int32_t>((x >> 23) & 0xFFu) - 127 + 15;
		std::uint32_t       man = x & 0x7FFFFFu;
		if (exp <= 0) {
			if (exp < -10) {
				return static_cast<std::uint16_t>(sign);
			}
			man |= 0x800000u;
			const std::uint32_t shift = static_cast<std::uint32_t>(14 - exp);
			std::uint32_t       h = man >> shift;
			if ((man >> (shift - 1)) & 1u) {
				++h;
			}
			return static_cast<std::uint16_t>(sign | h);
		}
		if (exp >= 31) {
			return static_cast<std::uint16_t>(sign | 0x7C00u);
		}
		std::uint32_t h = sign | (static_cast<std::uint32_t>(exp) << 10) | (man >> 13);
		if (man & 0x1000u) {
			++h;  // round
		}
		return static_cast<std::uint16_t>(h);
	}

	// Closest point on triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
	Vec ClosestOnTri(const Vec& p, const Vec& a, const Vec& b, const Vec& c)
	{
		const Vec   ab = b - a, ac = c - a, ap = p - a;
		const float d1 = ab.Dot(ap), d2 = ac.Dot(ap);
		if (d1 <= 0 && d2 <= 0) {
			return a;
		}
		const Vec   bp = p - b;
		const float d3 = ab.Dot(bp), d4 = ac.Dot(bp);
		if (d3 >= 0 && d4 <= d3) {
			return b;
		}
		const float vc = d1 * d4 - d3 * d2;
		if (vc <= 0 && d1 >= 0 && d3 <= 0) {
			return a + ab * (d1 / (d1 - d3));
		}
		const Vec   cp = p - c;
		const float d5 = ab.Dot(cp), d6 = ac.Dot(cp);
		if (d6 >= 0 && d5 <= d6) {
			return c;
		}
		const float vb = d5 * d2 - d1 * d6;
		if (vb <= 0 && d2 >= 0 && d6 <= 0) {
			return a + ac * (d2 / (d2 - d6));
		}
		const float va = d3 * d6 - d5 * d4;
		if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
			return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
		}
		const float denom = 1.0f / (va + vb + vc);
		return a + ab * (vb * denom) + ac * (vc * denom);
	}

	// Segment p0->p1 against triangle (Moller-Trumbore), both faces.
	// Where along p0 -> p1 (0..1) the segment crosses the triangle; negative when it does not.
	float SegmentHitT(const Vec& p0, const Vec& p1, const Vec& a, const Vec& b, const Vec& c)
	{
		const Vec   dir = p1 - p0;
		const Vec   e1 = b - a, e2 = c - a;
		const Vec   h = dir.Cross(e2);
		const float det = e1.Dot(h);
		if (std::fabs(det) < 1e-9f) {
			return -1.0f;
		}
		const float inv = 1.0f / det;
		const Vec   s = p0 - a;
		const float u = s.Dot(h) * inv;
		if (u < 0 || u > 1) {
			return -1.0f;
		}
		const Vec   q = s.Cross(e1);
		const float v = dir.Dot(q) * inv;
		if (v < 0 || u + v > 1) {
			return -1.0f;
		}
		const float t = e2.Dot(q) * inv;
		return t >= 0 && t <= 1 ? t : -1.0f;
	}

	bool SegmentHitsTri(const Vec& p0, const Vec& p1, const Vec& a, const Vec& b, const Vec& c)
	{
		const Vec   dir = p1 - p0;
		const Vec   e1 = b - a, e2 = c - a;
		const Vec   h = dir.Cross(e2);
		const float det = e1.Dot(h);
		if (std::fabs(det) < 1e-9f) {
			return false;
		}
		const float inv = 1.0f / det;
		const Vec   s = p0 - a;
		const float u = s.Dot(h) * inv;
		if (u < 0 || u > 1) {
			return false;
		}
		const Vec   q = s.Cross(e1);
		const float v = dir.Dot(q) * inv;
		if (v < 0 || u + v > 1) {
			return false;
		}
		const float t = e2.Dot(q) * inv;
		return t >= 0 && t <= 1;
	}
}
