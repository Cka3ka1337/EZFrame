// SPDX-License-Identifier: Unlicense
// sim.h: подставные шлем, контроллеры, трекеры на теле, запястье и в адаптере, качание мира шлема и шум — для live_test
// и driver_test
#pragma once
#include "align_live.h"
#include <random>
using namespace align;

struct Sim
{
	std::mt19937 g;
	std::normal_distribution<double> n;
	double ph[24];
	Q ra;
	V ta;
	double s;
	bool walk, head_on = false, table = false;
	double loose = 0, amp = .8, lie = 0; /* размах ходьбы; насколько трекер врёт вплотную к станции */
	V trip{};                            /* куда отошёл */
	V d{.02, -.03, .09};
	Q mq = expq({.4, -1.2, .8});

	Sim(unsigned seed, Q r, V t, double k, bool w) : g(seed), ra(r), ta(t), s(k), walk(w)
	{
		std::uniform_real_distribution<double> u(0, 6.28);
		for (double &x : ph) {
			x = u(g);
		}
	}

	V head(double t)
	{
		return walk ? trip + V{amp * std::sin(.21 * t + ph[0]), 1.6 + .02 * std::sin(1.9 * t),
							   amp * std::cos(.17 * t + ph[1])}
					: V{.03 * std::sin(.3 * t), 1.6, .02 * std::cos(.4 * t)};
	}

	double turn(double t) { return .5 * t + .8 * std::sin(.7 * t + ph[2]); }

	Pose hand(double t, int k)
	{
		const double y = turn(t) + (k ? .5 : -.5);
		Pose p;
		p.t = t;
		p.p = head(t) + V{std::sin(y) * (.45 + .1 * std::sin(1.3 * t + ph[3 + k])),
						  -.35 + .28 * std::sin((1.9 - .3 * k) * t + ph[5 + k]),
						  std::cos(y) * (.45 + .1 * std::cos(1.1 * t))};
		p.q = expq({0, y, 0}) * expq({.7 * std::sin((1.7 - .2 * k) * t + ph[7 + k]), .6 * std::sin(2.1 * t + ph[9 + k]),
									  .8 * std::sin(1.4 * t + ph[11 + k])});
		return p;
	}

	Pose body(double t, int k)
	{
		const double y = turn(t - .15 * k) * .8;
		Pose p;
		p.t = t;
		p.p = head(t) + V{.15 * std::sin(t + k), -.3 * k, .1 * std::cos(1.3 * t + k)};
		p.q = expq({0, y, 0}) *
			  expq({.25 * std::sin(1.1 * t + k), .1 * std::sin(1.7 * t + k), .2 * std::sin(.9 * t + 2 * k)});
		return p;
	}

	Pose wrist(double t)
	{
		Pose p = hand(t, 1);
		p.q = p.q * expq({.35 * std::sin(3.1 * t + ph[13]), .2 * std::sin(2.3 * t + ph[14]), .15 * std::sin(4.1 * t)});
		p.p = p.p + rot(p.q, {0, .02, .12});
		return p;
	}

	Pose skull(double t)
	{
		Pose p;
		p.t = t;
		p.p = head(t);
		p.q = expq({0, turn(t), 0}) * expq({.35 * std::sin(1.1 * t + ph[20]) + .15 * std::sin(2.7 * t),
											.3 * std::sin(1.6 * t + ph[21]), .2 * std::sin(.9 * t + ph[22])});
		return p;
	}

	Pose mounted(double t)
	{
		Pose p = head_on ? skull(t) : hand(t, 1);
		const Q w = loose ? expq(V{std::sin(5 * t), std::sin(3.3 * t), std::cos(4.1 * t)} * loose) : Q{};
		p.p = p.p + rot(p.q, d);
		p.q = p.q * w * mq;
		return p;
	}

	Pose lh(Pose p)
	{
		if (lie) {
			for (V b : {V{2.2, 2.2, 1.9}, V{-2.1, 2.1, 2.}, V{-2.2, 2.3, -1.9}, V{2.1, 2.2, -2.1}}) {
				const double r = len(p.p - b);
				if (r < .85 && r > .01) {
					p.p = p.p + (p.p - b) * (lie / r);
					p.q = expq(V{.5, 1, -.3} * lie) * p.q;
				}
			}
		}
		p.p = rot(inv(ra), p.p - ta) * (1 / s) + V{n(g), n(g), n(g)} * .0006;
		p.q = inv(ra) * p.q * expq(V{n(g), n(g), n(g)} * .0008);
		return p;
	}

	Pose hw(Pose p, double t)
	{
		const V a{std::sin(.13 * t + ph[15]) + .6 * std::sin(.41 * t + ph[16]),
				  std::sin(.11 * t + ph[17]) + .6 * std::sin(.37 * t + ph[18]), std::sin(.17 * t + ph[19])};
		const Q w = expq(a * (.15 / 57.3));
		const V h = head(t);
		p.p = h + rot(w, p.p - h) + V{n(g), n(g), n(g)} * .0018;
		p.q = w * p.q * expq(V{n(g), n(g), n(g)} * .004);
		return p;
	}
};
