// SPDX-License-Identifier: Unlicense
// mei.h: камера трекинга PICO 4 по заводскому sensor.yaml (omni + radtan): точка кадра → единичный луч в осях камеры. C и C++
#pragma once
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct mei { double R[3][3], t[3], xi, fu, fv, pu, pv, k1, k2, p1, p2; int ok; }; // R, t: тело (датчик головы) <- камера
static inline int mei_list(const char *s, const char *key, double *o, int n) { const char *p = strstr(s, key); if (!p || !(p = strchr(p, '['))) return 0; p++; for (int i = 0; i < n; i++) { char *e; while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r' || *p == '\t') p++; o[i] = strtod(p, &e); if (e == p) return 0; p = e; } return 1; }
static inline int mei_load(struct mei *c, const char *path) { memset(c, 0, sizeof *c); FILE *f = fopen(path, "rb"); if (!f) return 0; static char b[8192]; const size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0; double T[16], k[5], d[4]; const char *in = strstr(b, "\nintrinsics"); if (!mei_list(b, "data:", T, 16) || !in || !mei_list(in, "intrinsics", k, 5) || !mei_list(b, "distortion_coefficients", d, 4)) return 0; for (int i = 0; i < 3; i++) { for (int j = 0; j < 3; j++) c->R[i][j] = T[i * 4 + j]; c->t[i] = T[i * 4 + 3]; } c->xi = k[0]; c->fu = k[1]; c->fv = k[2]; c->pu = k[3]; c->pv = k[4]; c->k1 = d[0]; c->k2 = d[1]; c->p1 = d[2]; c->p2 = d[3]; return c->ok = 1; }
static inline void mei_ray(const struct mei *c, double u, double v, double r[3]) { const double x = (u - c->pu) / c->fu, y = (v - c->pv) / c->fv; double a = x, b = y; for (int i = 0; i < 25; i++) { const double q = a * a + b * b, m = 1 + c->k1 * q + c->k2 * q * q, dx = 2 * c->p1 * a * b + c->p2 * (q + 2 * a * a), dy = c->p1 * (q + 2 * b * b) + 2 * c->p2 * a * b; a = (x - dx) / m; b = (y - dy) / m; } const double q = a * a + b * b, s = 1 + (1 - c->xi * c->xi) * q, f = (c->xi + sqrt(s > 0 ? s : 0)) / (1 + q); r[0] = f * a; r[1] = f * b; r[2] = f - c->xi; const double n = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]); r[0] /= n; r[1] /= n; r[2] /= n; }
