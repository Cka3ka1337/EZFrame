// SPDX-License-Identifier: Unlicense
// Суставы OpenXR (26) → скелет SteamVR (31 кость, перчатка Index) и поза контроллера. Оси выведены из
// resources/skeletons/vr_glove_*_skeleton.glb
#pragma once
#include "hands_net.h"
#include <algorithm>
#include <cmath>

struct F3
{
	float x, y, z;
};

struct Q4
{
	float x, y, z, w;
};

inline F3 operator+(F3 a, F3 b)
{
	return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline F3 operator-(F3 a, F3 b)
{
	return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline F3 operator*(F3 a, float k)
{
	return {a.x * k, a.y * k, a.z * k};
}

inline float dot(F3 a, F3 b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline float len(F3 a)
{
	return std::sqrt(dot(a, a));
}

inline F3 cross(F3 a, F3 b)
{
	return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline Q4 operator*(Q4 a, Q4 b)
{
	return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
			a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

inline Q4 inv(Q4 q)
{
	return {-q.x, -q.y, -q.z, q.w};
}

inline F3 rot(Q4 q, F3 v)
{
	const F3 u{q.x, q.y, q.z}, t = cross(u, v) * 2;
	return v + t * q.w + cross(u, t);
}

inline Q4 norm(Q4 q)
{
	const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
	return l > 1e-6f ? Q4{q.x / l, q.y / l, q.z / l, q.w / l} : Q4{0, 0, 0, 1};
}

struct Pose
{
	F3 p;
	Q4 q;
};

inline Pose operator*(Pose a, Pose b)
{
	return {a.p + rot(a.q, b.p), norm(a.q * b.q)};
}

inline Pose inv(Pose a)
{
	const Q4 q = inv(a.q);
	return {rot(q, a.p) * -1, q};
}

// Поворот из осей: куда смотрят x, y, z кости в осях сустава
inline Q4 axes(F3 x, F3 y, F3 z)
{
	const float t = x.x + y.y + z.z;
	Q4 q;
	if (t > 0) {
		const float s = std::sqrt(t + 1) * 2;
		q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, s / 4};
	} else if (x.x > y.y && x.x > z.z) {
		const float s = std::sqrt(1 + x.x - y.y - z.z) * 2;
		q = {s / 4, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
	} else if (y.y > z.z) {
		const float s = std::sqrt(1 + y.y - x.x - z.z) * 2;
		q = {(y.x + x.y) / s, s / 4, (z.y + y.z) / s, (z.x - x.z) / s};
	} else {
		const float s = std::sqrt(1 + z.z - x.x - y.y) * 2;
		q = {(z.x + x.z) / s, (z.y + y.z) / s, s / 4, (x.y - y.x) / s};
	}
	return norm(q);
}

// device: поза «сырого» Index; кости относительно родителя
struct Skeleton
{
	Pose device, bone[31];
	float curl[5];
};

// Где у настоящего Index запястье относительно контроллера (открытая ладонь из его драйвера)
inline Pose index_wrist(bool right)
{
	const float s = right ? -1.f : 1.f;
	return {{-.034038f * s, .036503f, .164722f}, norm({-.078608f, -.920279f * s, .379296f * s, -.055147f})};
}

inline Skeleton to_skeleton(const hands_net_hand &h, bool right)
{
	Pose j[26];
	for (int i = 0; i < 26; i++) {
		j[i] = {{h.j[i].p[0], h.j[i].p[1], h.j[i].p[2]},
				norm({h.j[i].q[0] / 32767.f, h.j[i].q[1] / 32767.f, h.j[i].q[2] / 32767.f, h.j[i].q[3] / 32767.f})};
	}
	const Q4 finger = right ? axes({0, 0, 1}, {0, 1, 0}, {-1, 0, 0}) : axes({0, 0, -1}, {0, -1, 0}, {-1, 0, 0}),
			 wrist = right ? axes({0, -1, 0}, {-1, 0, 0}, {0, 0, -1}) : axes({0, 1, 0}, {1, 0, 0}, {0, 0, -1});
	Pose w[26];
	for (int i = 0; i < 26; i++) {
		w[i] = {j[i].p, norm(j[i].q * (i < 2 ? wrist : finger))};
	}
	Skeleton s;
	s.bone[0] = {{0, 0, 0}, {0, 0, 0, 1}};
	s.bone[1] = index_wrist(right);
	s.device = w[1] * inv(s.bone[1]);
	for (int i = 2; i < 26; i++) {
		const bool first = i == 2 || i == 6 || i == 11 || i == 16 || i == 21;
		s.bone[i] = inv(w[first ? 1 : i - 1]) * w[i];
	}
	const int last[5] = {4, 9, 14, 19, 24};
	for (int f = 0; f < 5; f++) {
		s.bone[26 + f] = inv(s.device) * w[last[f]];
	}
	// дальше 180° угол считается с другой стороны
	for (int f = 0; f < 5; f++) {
		const int a = f ? 6 + 5 * (f - 1) : 2, b = last[f];
		const F3 u = rot(j[a].q, {0, 0, -1}), v = rot(j[b].q, {0, 0, -1});
		const float ang = std::acos(std::clamp(dot(u, v), -1.f, 1.f)), side = dot(cross(u, v), rot(j[a].q, {1, 0, 0}));
		s.curl[f] = std::clamp((side > .3f ? 6.2832f - ang : ang) / (f ? 3.6f : 1.6f) - .05f, 0.f, 1.f);
	}
	return s;
}
