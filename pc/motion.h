// SPDX-License-Identifier: Unlicense
// Плавная рука между снимками: положение, поворот и пальцы ведутся непрерывно, новый снимок исправляет их за ~20–25 мс,
// а не прыжком.
#pragma once
#include "bones.h"

struct Motion
{
	Pose last{}, off{{0, 0, 0}, {0, 0, 0, 1}};
	F3 v{}, w{};
	double t = 0, fixed = 0;
	bool ok = false;
	Pose bone[31], want[31];
	double boned = 0;
	float tau = .015f, taub = .012f;

	// поворот → ось·угол
	static F3 log(Q4 q)
	{
		if (q.w < 0) {
			q = {-q.x, -q.y, -q.z, -q.w};
		}
		const F3 u{q.x, q.y, q.z};
		const float s = len(u);
		return s < 1e-6f ? u * 2 : u * (2 * std::atan2(s, q.w) / s);
	}

	static Q4 exp(F3 r)
	{
		const float a = len(r);
		if (a < 1e-6f) {
			return {0, 0, 0, 1};
		}
		const F3 u = r * (std::sin(a / 2) / a);
		return {u.x, u.y, u.z, std::cos(a / 2)};
	}

	static float fade(float x, float a, float b) { return std::clamp((x - a) / (b - a), 0.f, 1.f); }

	F3 vel() const { return v * fade(len(v), .03f, .20f); }

	F3 ang() const { return w * fade(len(w), .15f, .9f); }

	// мир: поворот слева
	Pose ahead(double T) const
	{
		const float dt = (float)std::clamp(T - t, -.05, .06);
		return {last.p + vel() * dt, norm(exp(ang() * dt) * last.q)};
	}

	Pose at(double now, double T) const
	{
		const Pose a = ahead(T);
		const float k = std::exp(-(float)(now - fixed) / tau);
		return {a.p + off.p * k, norm(exp(log(off.q) * k) * a.q)};
	}

	// ts: когда рука была такой; T: какое время сейчас показываем
	void add(double now, double T, double ts, const Pose &d, const Pose *b)
	{
		const double dt = ts - t;
		if (!ok || dt > .15 || dt <= 0) {
			if (ok && dt <= 0) {
				return;
			}
			last = d;
			v = w = F3{};
			t = ts;
			off = {{0, 0, 0}, {0, 0, 0, 1}};
			fixed = now;
			for (int i = 0; i < 31; i++) {
				bone[i] = want[i] = b[i];
			}
			boned = now;
			ok = true;
			return;
		}
		const Pose was = at(now, T);
		if (dt > .004) {
			const float k = dt > .028 ? .85f : .6f;
			v = v * (1 - k) + (d.p - last.p) * (float)(k / dt);
			w = w * (1 - k) + log(norm(d.q * inv(last.q))) * (float)(k / dt);
		}
		last = d;
		t = ts;
		const Pose a = ahead(T);
		off = {was.p - a.p, norm(was.q * inv(a.q))};
		fixed = now;
		if (len(off.p) > .25f) {
			off = {{0, 0, 0}, {0, 0, 0, 1}};
		}
		for (int i = 0; i < 31; i++) {
			want[i] = b[i];
		}
	}

	const Pose *bones(double now)
	{
		const float k = 1 - std::exp(-(float)std::clamp(now - boned, 0., .1) / taub);
		boned = now;
		for (int i = 0; i < 31; i++) {
			const Q4 a = bone[i].q;
			Q4 b = want[i].q;
			if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) {
				b = {-b.x, -b.y, -b.z, -b.w};
			}
			bone[i].q =
				norm({a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k, a.w + (b.w - a.w) * k});
			bone[i].p = bone[i].p + (want[i].p - bone[i].p) * k;
		}
		return bone;
	}
};
