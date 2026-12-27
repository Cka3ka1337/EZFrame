// SPDX-License-Identifier: GPL-2.0-only
// test_cam.c : модель камеры XR2 (CSID + запись кадров VFE480) вокруг НАСТОЯЩЕГО кода драйвера (вынут extract.py в DRV). Время идёт и во время чтения регистров (1,5 мкс каждое), поэтому гонки в микросекунды видны.
// Правда: какой кадр лежит в буфере и когда он начался. Проверка каждого отданного буфера: время = начало ЕГО кадра, картинка не перезаписывается. test_cam <кадров> <зерно> <режим> : 0 опоздания, 1 + голодание очереди, 2 + железо теряет адрес из очереди, 3 только опоздания 4-15 мс
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32; typedef unsigned long long u64; typedef int32_t s32; typedef long long s64; typedef uint8_t u8;
#define __iomem
#define READ_ONCE(x) (x)
#define NSEC_PER_SEC 1000000000L
#define USEC_PER_SEC 1000000L
#define lower_32_bits(x) ((u32)(x))
#define spin_lock_irqsave(l, f) ((void)(f = 0))
#define spin_unlock_irqrestore(l, f) ((void)(f))
static u64 mul_u64_u32_div(u64 a, u32 m, u32 d) { return (u64)((__uint128_t)a * m / d); }
static long said[4]; static bool loud;
#define dev_warn_ratelimited(dev, ...) do { said[0]++; if (loud) printf("      ядро: " __VA_ARGS__); } while (0)
#define dev_err_ratelimited(dev, ...) do { said[1]++; } while (0)
enum vb2_buffer_state { VB2_BUF_STATE_DONE, VB2_BUF_STATE_ERROR };
struct vb2_buffer { u64 timestamp; }; struct vbuf { struct vb2_buffer vb2_buf; unsigned sequence; };
struct camss_buffer { struct vbuf vb; u64 addr[3], queued; int id; long frame; bool torn, hw, user; u64 back; struct camss_buffer *next; };
struct csid_device; struct camss_buf_done_info { u32 status; bool dropped; u64 sof_ticks; };
struct csid_frame_ticks { u32 prev_sof, sof, eof; };
struct csid_hw_ops { u64 (*sof_ticks)(struct csid_device *, u8); void (*frame_ticks)(struct csid_device *, u8, struct csid_frame_ticks *); };
struct res { const struct csid_hw_ops *hw_ops; }; struct csid_device { const struct res *res; };
struct camss_video { struct csid_device *sof_csid; u8 sof_rdi; };
enum vfe_line_id { VFE_LINE_NONE = -1, L0 }; struct vfe_device; struct vfe_line;
struct vfe_output { u8 wm_idx[3]; struct camss_buffer *buf[2]; struct camss_buffer *pend; struct { int active_num; } gen2; int state; unsigned sequence, unmatched; };
struct vfe_line { enum vfe_line_id id; struct camss_video video_out; struct vfe_output output; };
struct vfe_hw_ops { void (*vfe_wm_update)(struct vfe_device *, u8, struct camss_buffer *, struct vfe_line *); void (*reg_update)(struct vfe_device *, enum vfe_line_id); };
struct vres { const struct vfe_hw_ops *hw_ops; }; struct camss { int *dev; };
struct vfe_device { struct vfe_line line[1]; enum vfe_line_id wm_output_map[1]; const struct vres *res; struct camss *camss; int output_lock, id; char *base; };
#define RDI_WM(n) (n)
#define VFE_BUS_WM_ADDR_STATUS_0(n) 0x68
#define VFE_BUS_WM_ADDR_STATUS_3(n) 0x74
#ifndef GAP
#define GAP 14303600 // от кадра сцены до кадра светодиодов, нс: зависит от выдержек
#endif
#ifndef TAKE
#define TAKE 3000 // за сколько запись берёт адрес после метки, нс
#endif
// --- железо: время в нс, счётчик 19,2 МГц
#define TICK(t) ((u64)((__uint128_t)(t) * 192 / 10000))
static u64 T = 1000000000ull; static u64 rnd; static u32 R(u32 n) { rnd = rnd * 6364136223846793005ull + 1442695040888963407ull; return n ? (u32)(rnd >> 33) % n : 0; }
#define NB 6
static struct camss_buffer B[NB]; static struct camss_buffer *fifo[16]; static int fn; static struct camss_buffer *cur, *last;
static u64 sofT[1 << 22]; static long frame = 0; static int phase = 0; static u64 nextT; static bool irq; static u32 rSof, rPrev, rEof; static u64 rSof64; static bool lose; static long lost, over;
static void hw(u64 until) { // события: 0 SOF, 1 запись взяла адрес, 2 EOF, 3 записан + прерывание
	while (nextT <= until) { switch (phase) {
		case 0: frame++; sofT[frame & 0x3fffff] = nextT; rPrev = rSof; rSof64 = TICK(nextT); rSof = (u32)rSof64; phase = 1; nextT += R(TAKE); break;
		case 1: if (lose && fn > 1 && !R(400)) { fifo[0]->hw = false; memmove(fifo, fifo + 1, --fn * sizeof *fifo); lost++; }
			if (fn) { cur = fifo[0]; memmove(fifo, fifo + 1, --fn * sizeof *fifo); } else over++;
			if (cur) { cur->torn = true; cur->hw = true; } phase = 2; nextT = sofT[frame & 0x3fffff] + 9475800; break;
		case 2: rEof = (u32)TICK(nextT); phase = 3; nextT += 1600 + R(26000); break;
		case 3: if (cur) cur->torn = false, cur->frame = frame, cur->hw = false; last = cur; irq = true; phase = 0; nextT = sofT[frame & 0x3fffff] + (frame & 1 ? GAP : 33333300 - GAP); if (nextT <= T) nextT = T + 1; break; } } }
static void adv(u64 ns) { hw(T + ns); T += ns; }
static u32 readl_relaxed(const void *a) { adv(700); u32 v = ((uintptr_t)a & 0xff) == 0x68 ? (last ? (u32)last->addr[0] : 0) : (cur ? (u32)cur->addr[0] : 0); adv(800); return v; }
static u64 arch_timer_read_counter(void) { adv(40); return TICK(T); } static u32 arch_timer_get_rate(void) { return 19200000; } static u64 ktime_get_ns(void) { adv(60); return T; }
static u64 op_sof(struct csid_device *c, u8 r) { (void)c; (void)r; adv(1500); u64 v = rSof64; adv(1500); return v; }
static void op_ticks(struct csid_device *c, u8 r, struct csid_frame_ticks *t) { (void)c; (void)r; adv(700); t->prev_sof = rPrev; adv(1500); t->sof = rSof; adv(1500); t->eof = rEof; adv(800); }
static void op_update(struct vfe_device *v, u8 w, struct camss_buffer *b, struct vfe_line *l) { (void)v; (void)w; (void)l; b->queued = TICK(T); adv(300); if (fn < 16) { fifo[fn++] = b; b->hw = true; } } static void op_reg(struct vfe_device *v, enum vfe_line_id i) { (void)v; (void)i; adv(300); }
static struct camss_buffer *vfe_buf_get_pending(struct vfe_output *o) { struct camss_buffer *b = o->pend; if (b) o->pend = b->next, b->next = 0; return b; }
static long good, wrongT, wrongP, errs, tornN, since, maxgap, dropsN; static u64 lastOut; static long hist[8];
static bool starving; static void vb2_buffer_done(struct vb2_buffer *vb, enum vb2_buffer_state s) {
	struct camss_buffer *b = (struct camss_buffer *)vb; adv(200); b->user = true; b->back = T + 1000000 + R(12000000) + (starving ? 400000000ull : 0);
	if (s == VB2_BUF_STATE_ERROR) { errs++; return; }
	if ((b->torn && phase != 3) || (cur == b && phase == 2)) { tornN++; return; } // этап 3: кадр кончился, последние байты дописываются 2-28 мкс, программа проснётся позже
	long fr = b->torn && cur == b ? frame : b->frame;
	double e = ((double)(s64)(vb->timestamp - sofT[fr & 0x3fffff])) / 1e6; if (e > .02 || e < -.02) { wrongT++; if (loud && wrongT < 12) printf("      кадр %ld: время мимо на %.3f мс\n", b->frame, e); } else good++;
	if (lastOut && T - lastOut > (u64)maxgap * 1000) maxgap = (T - lastOut) / 1000; lastOut = T; }
#include DRV
int main(int c, char **v) {
	long N = c > 1 ? atol(v[1]) : 100000; rnd = c > 2 ? strtoull(v[2], 0, 10) * 2654435761u + 12345 : 1; int mode = c > 3 ? atoi(v[3]) : 0; loud = c > 4; lose = mode == 2;
	static const struct csid_hw_ops co = {op_sof, op_ticks}; static const struct res cr = {&co}; static struct csid_device cs = {&cr}; static const struct vfe_hw_ops vo = {op_update, op_reg}; static const struct vres vr = {&vo}; static struct camss cm; static struct vfe_device d; d.res = &vr; d.camss = &cm; d.wm_output_map[0] = L0; d.line[0].id = L0; d.line[0].video_out.sof_csid = &cs; static char base[256] __attribute__((aligned(256))); d.base = base; struct vfe_output *o = &d.line[0].output;
	for (int i = 0; i < NB; i++) { B[i].id = i; B[i].addr[0] = 0x10000000 + i * 0x4b000; } for (int i = 0; i < 2; i++) { o->buf[i] = &B[i]; op_update(&d, 0, &B[i], 0); } o->gen2.active_num = 2; for (int i = 2; i < NB; i++) { B[i].next = o->pend; o->pend = &B[i]; }
	nextT = T + 1000000; long late = 0, longest = 0, stuck = 0; u64 lastgood = T; long g0 = 0;
	while (frame < N) {
		u64 n = nextT > T ? nextT - T : 0; adv(n + 1);
		if (irq) { u32 us = 5 + R(40); if (!R(mode == 3 ? 3 : 60)) { us = mode == 3 ? 4000 + R(11000) : R(2) ? R(20000) : R(150000); late++; if (us > longest) longest = us; } adv(us * 1000ull); irq = false; adv(4500); vfe_wm_done(&d, 0); }
		starving = mode >= 1 && !R(3000) ? true : starving && R(20); 
		for (int i = 0; i < NB; i++) if (B[i].user && T >= B[i].back) { struct camss_buffer *b = &B[i]; b->user = false; b->next = 0; int k = !o->buf[0] ? 0 : !o->buf[1] ? 1 : -1; if (k >= 0) { o->buf[k] = b; o->gen2.active_num++; op_update(&d, 0, b, 0); } else { struct camss_buffer **p = &o->pend; while (*p) p = &(*p)->next; *p = b; } }
		if (good != g0) { g0 = good; lastgood = T; } else if (T - lastgood > 3000000000ull) { stuck++; lastgood = T; if (loud) printf("      ВСТАЛА на %.1f с\n", T / 1e9); } }
	printf("кадров %ld, опозданий %ld (до %ld мс) | отдано верно %ld, ВРЕМЯ ЧУЖОЕ %ld, КАРТИНКА РВАНАЯ %ld, с ошибкой %ld | вставала на 3 с: %ld, самый долгий перерыв %.0f мс | адресов потеряно %ld, сообщений %ld\n", frame, late, longest / 1000, good, wrongT, tornN, errs, stuck, maxgap / 1e3, lost, said[0]);
	return wrongT || tornN || stuck; }
