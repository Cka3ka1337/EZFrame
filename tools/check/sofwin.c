// SPDX-License-Identifier: Unlicense
// sofwin [с=3] [ядро=3] : (на шлеме, root, камеры идут) ТОЛЬКО ЧТЕНИЕ регистров CSID и VFE (XR2/SM8250): через сколько мкс после аппаратной метки начала кадра (SOF) запись переходит на следующий буфер (+74), кончается кадр (EOF), меняется «последний записанный» (+68); совпадает ли PREV_SOF с прошлой меткой
#define _GNU_SOURCE
#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
static inline uint64_t cnt(void) { uint64_t v; __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(v)); return v; }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return (x > y) - (x < y); }
static void show(const char *n, double *v, int c) { if (!c) { printf("   %-46s нет\n", n); return; } qsort(v, c, sizeof *v, cmp); printf("   %-46s от %9.1f, середина %9.1f, до %9.1f мкс (%d)\n", n, v[0], v[c / 2], v[c - 1], c); }
int main(int c, char **v) {
	static const struct { const char *n; uint32_t base, csid, wm; } V[4] = {{"vfe0", 0x0acb4000, 0x1200 + 0x390, 0xaa00 + 0x200 + 23 * 0x100}, {"vfe1", 0x0acc3000, 0x1200 + 0x390, 0xaa00 + 0x200 + 23 * 0x100}, {"lite0", 0x0acd9000, 0x200 + 0x290, 0x1a00 + 0x200}, {"lite1", 0x0acdb200, 0x200 + 0x290, 0x1a00 + 0x200}};
	cpu_set_t s; CPU_ZERO(&s); CPU_SET(c > 2 ? atoi(v[2]) : 3, &s); sched_setaffinity(0, sizeof s, &s); double f0; { uint64_t q; __asm__("mrs %0, cntfrq_el0" : "=r"(q)); f0 = q / 1e6; }
	int f = open("/dev/mem", O_RDONLY | O_SYNC); if (f < 0) { perror("/dev/mem"); return 1; }
	enum { N = 4000 }; static double at[4][N], eo[4][N], dn[4][N], gap[4][N], blind[4][N]; int na[4] = {0}, ne[4] = {0}, nd[4] = {0}, ng[4] = {0}, nb[4] = {0}, pok[4] = {0}, pbad[4] = {0};
	volatile uint32_t *cs[4], *wm[4]; for (int i = 0; i < 4; i++) { for (int k = 0; k < 2; k++) { uint32_t p = V[i].base + (k ? V[i].wm : V[i].csid); char *m = mmap(0, 0x2000, PROT_READ, MAP_SHARED, f, p & ~0xfffu); if (m == MAP_FAILED) { perror("mmap"); return 1; } *(k ? &wm[i] : &cs[i]) = (volatile uint32_t *)(m + (p & 0xfff)); } printf("%-5s", V[i].n); for (int k = 0; k < 8; k++) printf(" %08x", cs[i][k]); puts(""); }
	uint32_t sof[4], a[4], d[4], e[4]; for (int i = 0; i < 4; i++) sof[i] = cs[i][0], a[i] = wm[i][0x74 / 4], d[i] = wm[i][0x68 / 4], e[i] = cs[i][4]; uint32_t old[4] = {0}; uint64_t seen[4] = {0}; int first[4] = {1, 1, 1, 1};
	uint64_t end = cnt() + (uint64_t)((c > 1 ? atof(v[1]) : 3) * 1e6 * f0);
	while (cnt() < end) for (int i = 0; i < 4; i++) {
		uint32_t s1 = cs[i][0], prev = cs[i][2]; uint32_t t = (uint32_t)cnt();
		if (s1 != sof[i]) { if (!first[i] && ng[i] < N) gap[i][ng[i]++] = (uint32_t)(s1 - sof[i]) / f0; if (cs[i][0] == s1) { if (prev == sof[i]) pok[i]++; else pbad[i]++; } old[i] = sof[i]; sof[i] = s1; first[i] = 0; seen[i] = 1; if (nb[i] < N) blind[i][nb[i]++] = (uint32_t)(t - s1) / f0; }
		uint32_t a1 = wm[i][0x74 / 4]; t = (uint32_t)cnt(); if (a1 != a[i]) { a[i] = a1; if (seen[i] && na[i] < N) at[i][na[i]++] = (int32_t)(t - cs[i][0]) / f0; }
		uint32_t e1 = cs[i][4]; if (e1 != e[i]) { e[i] = e1; if (seen[i] && ne[i] < N) eo[i][ne[i]++] = (int32_t)(e1 - cs[i][0]) / f0; }
		uint32_t d1 = wm[i][0x68 / 4]; t = (uint32_t)cnt(); if (d1 != d[i]) { d[i] = d1; if (seen[i] && nd[i] < N) dn[i][nd[i]++] = (int32_t)(t - cs[i][0]) / f0; } }
	for (int i = 0; i < 4; i++) { printf("%s: PREV_SOF = прошлая метка: %d раз, нет: %d\n", V[i].n, pok[i], pbad[i]); show("от SOF до SOF", gap[i], ng[i]); show("SOF -> увидели новую метку", blind[i], nb[i]); show("SOF -> запись взяла следующий буфер (+74)", at[i], na[i]); show("SOF -> EOF (метка)", eo[i], ne[i]); show("SOF -> буфер записан (+68)", dn[i], nd[i]); }
	return 0; }
