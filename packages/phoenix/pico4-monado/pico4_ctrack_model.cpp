// Copyright 2026, overpressure contributors.
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief  Cameras, LED models, visibility and the identification table (see pico4_ctrack_model.hpp).
 * @ingroup drv_pico4
 */

#include "pico4_ctrack_model.hpp"

#include "pico4_ctrack_blob.hpp" // stock_sort

#include <algorithm>
#include <cmath>
#include <map>

namespace pico4::ctrack {

/*
 *
 * Camera.
 *
 */

Vec2
Camera::distort(const Vec2 &m) const
{
	double x = m.x(), y = m.y(), r2 = x * x + y * y;
	double rad = k1 * r2 + k2 * r2 * r2;
	return Vec2(x + x * rad + 2 * p1 * x * y + p2 * (r2 + 2 * x * x),
	            y + y * rad + p1 * (r2 + 2 * y * y) + 2 * p2 * x * y);
}

bool
Camera::project2d(const Vec3 &p, Vec2 &out) const
{
	double den = p.z() + xi * p.norm();
	if (!(den > 1e-12)) {
		out = Vec2(-1000.0, -1000.0);
		return false;
	}
	out = Vec2(p.x() / den, p.y() / den);
	return true;
}

bool
Camera::world2cam(const Vec3 &p, Vec2 &out) const
{
	Vec2 m;
	if (!project2d(p, m)) {
		out = m;
		return false;
	}
	Vec2 d = distort(m);
	out = Vec2(fu * d.x() + pu, fv * d.y() + pv);
	return true;
}

Vec3
Camera::cam2world(const Vec2 &px) const
{
	Vec2 target((px.x() - pu) / fu, (px.y() - pv) / fv), m = target;
	// Fixed-point undistortion; the distortion of these lenses is mild over the image.
	for (int i = 0; i < 20; i++) {
		m -= distort(m) - target;
	}
	double r2 = m.squaredNorm();
	double f = (xi + std::sqrt(1.0 + (1.0 - xi * xi) * r2)) / (1.0 + r2);
	return Vec3(f * m.x(), f * m.y(), f - xi).normalized();
}

double
Camera::error_multiplier() const
{
	return std::abs(fu);
}


/*
 *
 * Visibility.
 *
 */

std::vector<std::pair<int, double>>
visible_leds(const LedModel &model, const Quat &q_MC, const Vec3 &b)
{
	Vec3 c = -(q_MC * b);
	std::vector<std::pair<int, double>> out;
	for (int i = 0; i < kLeds; i++) {
		double cos_a = model.normal[i].dot((c - model.position[i]).normalized());
		if (cos_a >= 0.0) {
			out.emplace_back(i, cos_a);
		}
	}
	std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
	return out;
}


/*
 *
 * Identification table.
 *
 */

void
basis_descriptor(const Vec3 &f_a, const Vec3 &f_b, const Vec3 *others, int n, Vec2 *out)
{
	// The bisector of the basis bearings onto the optical axis, then their difference onto +x.
	Quat r1 = Quat::FromTwoVectors((f_a + f_b).normalized(), Vec3::UnitZ());
	Vec3 a = r1 * f_a, b = r1 * f_b;
	double angle = std::atan2(b.y() - a.y(), b.x() - a.x());
	Quat r = Quat(Eigen::AngleAxisd(-angle, Vec3::UnitZ())) * r1;
	auto plane = [&](const Vec3 &f) {
		Vec3 g = r * f;
		return Vec2(g.x() / g.z(), g.y() / g.z());
	};
	Vec2 pa = plane(f_a), pb = plane(f_b);
	double s = 2.0 / (pb - pa).norm();
	for (int i = 0; i < n; i++) {
		out[i] = s * plane(others[i]);
	}
}

namespace {

//! The 44 LED groups of five whose image patterns the table holds.
const int kGroups[44][5] = {
    {0, 1, 2, 3, 4},      {0, 1, 2, 3, 6},      {0, 1, 2, 3, 8},      {0, 1, 2, 10, 11},    {0, 1, 6, 7, 8},
    {0, 1, 10, 11, 12},   {0, 1, 11, 12, 13},   {0, 11, 12, 13, 14},  {0, 11, 12, 13, 15},  {0, 13, 14, 15, 17},
    {0, 14, 15, 16, 18},  {1, 2, 3, 4, 6},      {1, 2, 3, 6, 8},      {1, 2, 6, 8, 10},     {1, 8, 9, 10, 11},
    {1, 9, 10, 11, 12},   {3, 8, 9, 10, 11},    {3, 9, 10, 11, 12},   {5, 6, 7, 8, 9},      {5, 7, 9, 12, 14},
    {5, 8, 9, 10, 12},    {6, 7, 8, 9, 10},     {6, 7, 8, 9, 12},     {6, 8, 10, 11, 13},   {7, 8, 9, 10, 11},
    {7, 9, 12, 14, 16},   {8, 9, 10, 11, 12},   {8, 9, 10, 11, 13},   {8, 10, 11, 13, 15},  {9, 10, 11, 12, 13},
    {9, 12, 14, 16, 18},  {10, 11, 12, 13, 14}, {10, 11, 13, 15, 17}, {11, 12, 13, 14, 15}, {11, 12, 13, 14, 16},
    {11, 12, 14, 16, 18}, {11, 13, 15, 17, 19}, {12, 13, 14, 15, 16}, {12, 14, 15, 16, 18}, {12, 14, 16, 17, 18},
    {13, 14, 15, 16, 17}, {13, 14, 15, 16, 18}, {14, 15, 16, 17, 18}, {15, 16, 17, 18, 19},
};
constexpr int kViewpoints = 200;
constexpr double kViewRadius = 0.6;   //!< metres around the LED centroid
constexpr double kMatchRadius = 0.21; //!< per descriptor point, basis length 2
constexpr size_t kLanes = 16;         //!< Table records looked at together: a loop of this length becomes vector code.

/*!
 * Mark the records of a block whose first point lies near (c[0], c[1]) and the second near (c[2], c[3]), in single
 * precision: more than the match radius allows, never fewer (@ref room). Returns whether there are any.
 */
inline bool
near_block(const float *__restrict x0, const float *__restrict y0, const float *__restrict x1, const float *__restrict y1,
           const float *__restrict c, const float *__restrict limit, uint32_t *__restrict hit)
{
	const float cx0 = c[0], cy0 = c[1], cx1 = c[2], cy1 = c[3], l0 = limit[0], l1 = limit[1];
	uint32_t any = 0;
	for (size_t k = 0; k < kLanes; k++) {
		const float dx = x0[k] - cx0, dy = y0[k] - cy0, ex = x1[k] - cx1, ey = y1[k] - cy1;
		hit[k] = (uint32_t)(dx * dx + dy * dy <= l0) & (uint32_t)(ex * ex + ey * ey <= l1);
		any |= hit[k];
	}
	return any != 0;
}

//! The match radius squared, with room for single precision's error at @p c.
inline float
room(const Vec2 &c)
{
	const double r = kMatchRadius + 1e-6 * (1.0 + std::fabs(c.x()) + std::fabs(c.y()));
	return (float)(r * r * (1.0 + 1e-6));
}

} // namespace

void
IdTable::generate(const LedModel &left)
{
	Vec3 centroid = Vec3::Zero();
	for (const Vec3 &p : left.position) {
		centroid += p;
	}
	centroid /= kLeds;
	std::vector<IdRecord> records;
	const double golden = M_PI * (3.0 - std::sqrt(5.0));
	for (int k = 0; k < kViewpoints; k++) {
		double y = 1.0 - 2.0 * k / (kViewpoints - 1);
		double r = std::sqrt(std::max(0.0, 1.0 - y * y)), phi = k * golden;
		Vec3 c = centroid + kViewRadius * Vec3(r * std::cos(phi), y, r * std::sin(phi));
		std::vector<IdRecord> view;
		for (const auto &g : kGroups) {
			bool facing = true;
			for (int i : g) {
				facing = facing && left.normal[i].dot(c - left.position[i]) > 0.0;
			}
			if (!facing) {
				continue;
			}
			for (int ia = 0; ia < 5; ia++) {
				for (int ib = 0; ib < 5; ib++) {
					if (ia == ib) {
						continue;
					}
					IdRecord rec;
					rec.ids[0] = g[ia];
					rec.ids[1] = g[ib];
					Vec3 other[3];
					for (int i = 0, n = 0; i < 5; i++) {
						if (i != ia && i != ib) {
							rec.ids[2 + n] = g[i];
							other[n++] = (left.position[g[i]] - c).normalized();
						}
					}
					Vec2 pts[3];
					basis_descriptor((left.position[g[ia]] - c).normalized(),
					                 (left.position[g[ib]] - c).normalized(), other, 3, pts);
					std::copy(pts, pts + 3, rec.pts.begin());
					view.push_back(rec);
				}
			}
		}
		std::sort(view.begin(), view.end(), [](const IdRecord &a, const IdRecord &b) { return a.ids < b.ids; });
		records.insert(records.end(), view.begin(), view.end());
	}
	load(std::move(records));
}

void
IdTable::load(std::vector<IdRecord> records)
{
	records_ = std::move(records);
	build_grid();
}

void
IdTable::build_grid()
{
	// Equal-frequency bins of the first descriptor point, x and y separately.
	auto edges = [&](int axis) {
		std::vector<double> v;
		for (const IdRecord &r : records_) {
			v.push_back(r.pts[0][axis]);
		}
		// Ascending: initP5PList's std::sort (0x2851c4) has the inlined comparator a < b (0x28526c).
		std::sort(v.begin(), v.end());
		std::vector<double> e;
		if (v.empty()) {
			return e;
		}
		size_t step = v.size() / kBins;
		for (int k = 0; k < kBins; k++) {
			e.push_back(v[std::min(v.size() - 1, k * step)]);
		}
		e.push_back(v.back() + 1e-8);
		return e;
	};
	edges_x_ = edges(0);
	edges_y_ = edges(1);
	cells_.assign(kBins * kBins + 1, 0);
	std::vector<uint32_t> cell(records_.size());
	for (size_t i = 0; i < records_.size(); i++) {
		int bx = bin(edges_x_, records_[i].pts[0].x()), by = bin(edges_y_, records_[i].pts[0].y());
		cell[i] = (uint32_t)(bx * kBins + by);
		cells_[cell[i] + 1]++;
	}
	for (int c = 0; c < kBins * kBins; c++) {
		cells_[c + 1] += cells_[c];
	}
	order_.assign(records_.size(), 0);
	for (std::vector<float> &v : near_) {
		v.assign(records_.size() + kLanes, 1e30f); // the last block reads on, over records that match nothing
	}
	std::vector<uint32_t> next(cells_.begin(), cells_.end() - 1);
	for (size_t i = 0; i < records_.size(); i++) {
		uint32_t at = next[cell[i]]++;
		order_[at] = (int)i;
		for (int k = 0; k < 4; k++) {
			near_[k][at] = (float)records_[i].pts[k / 2][k % 2];
		}
	}
}

int
IdTable::bin(const std::vector<double> &edges, double v) const
{
	if (edges.empty() || v < edges[0] + 1e-8) {
		return 0;
	}
	auto it = std::upper_bound(edges.begin(), edges.end(), v); // first edge greater than v
	int k = it == edges.end() ? kBins : (int)(it - edges.begin()) - 1;
	return std::min(std::max(k, 0), kBins - 1);
}

std::vector<std::vector<std::pair<int, int>>>
IdTable::lookup(const std::vector<Vec3> &bearings, bool mirror, int max_lists) const
{
	std::vector<std::vector<std::pair<int, int>>> out;
	int n = (int)bearings.size();
	if (n < 5 || records_.empty()) {
		return out;
	}
	using Vote = std::array<std::pair<int, int>, 5>;
	std::vector<std::pair<Vote, int>> votes; // in the order first found
	std::map<Vote, size_t> index;
	const double r2 = kMatchRadius * kMatchRadius;
	std::vector<int> others, found;
	std::vector<Vec3> rest;
	std::vector<Vec2> q;
	for (int i = 0; i < n; i++) {
		for (int j = i + 1; j < n; j++) {
			others.clear();
			rest.clear();
			for (int o = 0; o < n; o++) {
				if (o != i && o != j) {
					others.push_back(o);
					rest.push_back(bearings[o]);
				}
			}
			q.resize(rest.size());
			basis_descriptor(bearings[i], bearings[j], rest.data(), (int)rest.size(), q.data());
			if (mirror) {
				for (Vec2 &p : q) {
					p.y() = -p.y();
				}
			}
			for (size_t k1 = 0; k1 < others.size(); k1++) {
				// The grid cells a square around the disc of the match radius touches.
				const Vec2 &c = q[k1];
				int x0 = bin(edges_x_, c.x() - kMatchRadius), x1 = bin(edges_x_, c.x() + kMatchRadius);
				int y0 = bin(edges_y_, c.y() - kMatchRadius), y1 = bin(edges_y_, c.y() + kMatchRadius);
				for (size_t k2 = 0; k2 < others.size(); k2++) {
					if (k2 == k1) {
						continue;
					}
					// Records whose first point lies within the radius of k1's, and the second of k2's.
					const Vec2 &d = q[k2];
					const float centre[4] = {(float)c.x(), (float)c.y(), (float)d.x(), (float)d.y()};
					const float limit[2] = {room(c), room(d)};
					found.clear();
					for (int bx = x0; bx <= x1; bx++) {
						const size_t end = cells_[bx * kBins + y1 + 1];
						for (size_t at = cells_[bx * kBins + y0]; at < end; at += kLanes) {
							uint32_t hit[kLanes];
							if (!near_block(near_[0].data() + at, near_[1].data() + at, near_[2].data() + at,
							                near_[3].data() + at, centre, limit, hit)) {
								continue;
							}
							for (size_t k = 0; k < kLanes && at + k < end; k++) {
								if (hit[k] == 0) {
									continue;
								}
								const IdRecord &r = records_[order_[at + k]];
								if ((r.pts[0] - c).squaredNorm() <= r2 && (r.pts[1] - d).squaredNorm() <= r2) {
									found.push_back(order_[at + k]);
								}
							}
						}
					}
					if (found.empty()) {
						continue;
					}
					for (size_t k3 = 0; k3 < others.size(); k3++) {
						if (k3 == k1 || k3 == k2) {
							continue;
						}
						for (int r : found) {
							if ((records_[r].pts[2] - q[k3]).squaredNorm() > r2) {
								continue;
							}
							const auto &ids = records_[r].ids;
							Vote v = {{{i, ids[0]}, {j, ids[1]}, {others[k1], ids[2]}, {others[k2], ids[3]},
							           {others[k3], ids[4]}}};
							std::sort(v.begin(), v.end());
							auto [it, fresh] = index.emplace(v, votes.size());
							if (fresh) {
								votes.emplace_back(v, 1);
							} else {
								votes[it->second].second++;
							}
						}
					}
				}
			}
		}
	}
	// Comparator 0x338178 is count(a) > count(b); the sort is the stock std::sort of idvote
	// (0x339b04, insertion sort only up to 6 elements), so equal counts end up in its order.
	stock_sort(votes.begin(), votes.end(), [](const auto &a, const auto &b) { return a.second > b.second; }, 6);
	for (size_t k = 0; k < votes.size() && (int)k < max_lists; k++) {
		out.emplace_back(votes[k].first.begin(), votes[k].first.end());
	}
	return out;
}

} // namespace pico4::ctrack
