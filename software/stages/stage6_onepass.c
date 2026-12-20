#include <stdlib.h>
#include <unistd.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "kann/kann.h"
#include "kann/kann_data.h"

#ifndef ECE695R
#define ECE695R 1
#endif

#define NUM_TEST_IMAGES 100

#if ECE695R
#include "ece695r/ece695r_timer.h"
#include "ece695r/ece695r_video.h"
#include "ece695r/ece695r_files.h"
#include "xil_cache.h"
#define USE_HDMI_DISPLAY 1
#endif

#define ST_PROFILE_LAYERS 1
#include "stage_timing.h"

#define UART_16550 1
#define UART_BAUD  1562500u
#define UART_CLK   100000000u
#if ECE695R && UART_16550
#include "xuartns550_l.h"
#endif

#define UART_TX_IRQ 1

#define ACCEL_MODE 2

#define ACC_DIAG 0

#if ECE695R && ACCEL_MODE
#include <math.h>
#include <stdint.h>
#include "xil_io.h"
#include "xparameters.h"
#ifndef XPAR_MLP_ACCEL_AXI_0_BASEADDR
#define XPAR_MLP_ACCEL_AXI_0_BASEADDR 0x4000
#endif

#if UART_16550 && UART_TX_IRQ
#include <stdarg.h>
#include "mb_interface.h"
#if defined(XPAR_XINTC_0_BASEADDR)
#define INTC_BASE XPAR_XINTC_0_BASEADDR
#elif defined(XPAR_INTC_0_BASEADDR)
#define INTC_BASE XPAR_INTC_0_BASEADDR
#elif defined(XPAR_AXI_INTC_0_BASEADDR)
#define INTC_BASE XPAR_AXI_INTC_0_BASEADDR
#elif defined(XPAR_MICROBLAZE_0_AXI_INTC_BASEADDR)
#define INTC_BASE XPAR_MICROBLAZE_0_AXI_INTC_BASEADDR
#else
#define INTC_BASE 0x41200000
#endif
#define INTC_ISR 0x00
#define INTC_IER 0x08
#define INTC_IAR 0x0C
#define INTC_MER 0x1C
#define UART_IN  0x1u
#define UART_BASE STDOUT_BASEADDRESS
#define UART_FIFO 16

#define TXQ_SIZE 4096u
static volatile uint8_t  txq[TXQ_SIZE];
static volatile uint32_t txq_head;
static volatile uint32_t txq_tail;
static volatile uint32_t txq_irqs;

static void uart_tx_isr(void *unused)
{
	uint32_t pend = Xil_In32(INTC_BASE + INTC_ISR);
	(void)unused;
	if (pend & UART_IN) {
		(void)XUartNs550_ReadReg(UART_BASE, XUN_IIR_OFFSET);
		if (XUartNs550_ReadReg(UART_BASE, XUN_LSR_OFFSET) & XUN_LSR_TX_BUFFER_EMPTY) {
			uint32_t t = txq_tail;
			int n = UART_FIFO;
			while (n-- > 0 && t != txq_head) {
				XUartNs550_WriteReg(UART_BASE, XUN_THR_OFFSET, txq[t]);
				t = (t + 1) & (TXQ_SIZE - 1);
			}
			txq_tail = t;
		}
		if (txq_tail == txq_head)
			XUartNs550_WriteReg(UART_BASE, XUN_IER_OFFSET, 0);
		++txq_irqs;
	}
	Xil_Out32(INTC_BASE + INTC_IAR, pend);
}

static void txq_put(const char *b, int n)
{
	while (n > 0) {
		uint32_t next = (txq_head + 1) & (TXQ_SIZE - 1);
		if (next == txq_tail) {
			XUartNs550_WriteReg(UART_BASE, XUN_IER_OFFSET, XUN_IER_TX_EMPTY);
			continue;
		}
		txq[txq_head] = (uint8_t)*b++;
		txq_head = next;
		--n;
	}
	XUartNs550_WriteReg(UART_BASE, XUN_IER_OFFSET, XUN_IER_TX_EMPTY);
}

static void uart_tx_printf(const char *fmt, ...)
{
	char b[128];
	va_list ap;
	int n;
	va_start(ap, fmt);
	n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof b - 1) n = (int)sizeof b - 1;
	if (n > 0) txq_put(b, n);
}

static void uart_tx_drain(void)
{
	while (txq_tail != txq_head)
		;
	while (!(XUartNs550_ReadReg(UART_BASE, XUN_LSR_OFFSET) & XUN_LSR_TX_EMPTY))
		;
}

void mlp_irq_entry(void) __attribute__((interrupt_handler, used));
void mlp_irq_entry(void)
{
	uart_tx_isr(0);
}

static void uart_tx_irq_init(void)
{
	txq_head = txq_tail = txq_irqs = 0;
	XUartNs550_WriteReg(UART_BASE, XUN_IER_OFFSET, 0);
	Xil_Out32(INTC_BASE + INTC_IAR, 0xFFFFFFFFu);
	Xil_Out32(INTC_BASE + INTC_IER, UART_IN);
	Xil_Out32(INTC_BASE + INTC_MER, 0x3u);
	microblaze_enable_interrupts();
}

static void uart_tx_irq_off(void)
{
	microblaze_disable_interrupts();
	XUartNs550_WriteReg(UART_BASE, XUN_IER_OFFSET, 0);
	Xil_Out32(INTC_BASE + INTC_MER, 0);
}
#define LOOP_PRINTF uart_tx_printf
#else
#define LOOP_PRINTF printf
#endif

#define ACC_BASE       XPAR_MLP_ACCEL_AXI_0_BASEADDR
#define ACC_WR(off, v) Xil_Out32(ACC_BASE + (off), (u32)(v))
#define ACC_RD(off)    Xil_In32(ACC_BASE + (off))

#define ACC_CTRL    0x00
#define ACC_STATUS  0x04
#define ACC_CFG     0x08
#define ACC_N_IN    0x0C
#define ACC_N_OUT   0x10
#define ACC_W_BASE  0x14
#define ACC_B_BASE  0x18
#define ACC_SHIFT   0x1C
#define ACC_W_PTR   0x20
#define ACC_W_DATA  0x24
#define ACC_W_DATA2 0x28
#define ACC_X_PTR   0x2C
#define ACC_X_DATA2 0x34
#define ACC_B_PTR   0x38
#define ACC_B_DATA  0x3C
#define ACC_R_PTR   0x40
#define ACC_R_DATA  0x44
#define ACC_CYCLES  0x48
#define ACC_ID      0x4C
#define ACC_SCRATCH 0x50
#define ACC_PARAMS  0x54

#define CFG_RELU  0x1
#define CFG_BIAS  0x2
#define CFG_SRC_H 0x4
#define CFG_DST_H 0x8

#define F_X    14
#define FW1    15
#define FH     9
#define FW2    13
#define F_OUT  16
#define SH_RAW 13
#define SH_H   20
#define SH_Z   6
#define N_IN   784
#define N_H    64
#define N_OUT  10
#define B2_BASE 64

static int      acc_p;
static u32      acc_w2_base;
static float   *acc_w1;
static kad_op_f acc_cmul_sw;
static int      acc_cmul_op = -1;
static int16_t  acc_w1q[N_H * N_IN], acc_w2q[N_OUT * N_H];
static int32_t  acc_b1q[N_H], acc_b2q[N_OUT];
static u32      acc_core1, acc_core2;

static int32_t acc_q(float v, float scale, int bits)
{
	float t = v * scale;
	float r = floorf(t);
	float lim = (float)((int64_t)1 << (bits - 1));
	if (t - r >= 0.5f) r += 1.0f;
	if (r >= lim) return (int32_t)(((int64_t)1 << (bits - 1)) - 1);
	if (r < -lim) return (int32_t)(-((int64_t)1 << (bits - 1)));
	return (int32_t)r;
}

static inline u32 acc_q_x(float v)
{
	union { float f; u32 u; } b;
	u32 e, m, s, r;
	b.f = v;
	if (b.u & 0x80000000u) return (uint16_t)acc_q(v, (float)(1 << F_X), 16);
	e = (b.u >> 23) & 0xffu;
	if (e == 0) return 0;
	if (e >= 128) return 0x7fff;
	m = (b.u & 0x7fffffu) | 0x800000u;
	s = 136u - e;
	if (s > 25) return 0;
	r = (m + (1u << (s - 1))) >> s;
	return r > 0x7fffu ? 0x7fffu : r;
}

static inline int32_t acc_q16i(float v, int frac)
{
	union { float f; u32 u; } b;
	u32 sign, e, m, mag;
	int s;
	b.f = v;
	sign = b.u >> 31;
	e = (b.u >> 23) & 0xffu;
	if (e == 0) return 0;
	if ((int)e >= 142 - frac) return sign ? -32768 : 32767;
	s = 150 - frac - (int)e;
	if (s > 24) return 0;
	m = (b.u & 0x7fffffu) | 0x800000u;
	mag = (m + (1u << (s - 1)) - sign) >> s;
	if (sign) return -(int32_t)mag;
	return mag > 32767u ? 32767 : (int32_t)mag;
}

static void acc_run(void)
{
	ACC_WR(ACC_CTRL, 1);
	while ((ACC_RD(ACC_STATUS) & 2u) == 0)
		;
}

static void acc_load_input(const float *x)
{
	int i;
	ACC_WR(ACC_X_PTR, 0);
	for (i = 0; i < N_IN; i += 2)
		ACC_WR(ACC_X_DATA2, acc_q_x(x[i]) | (acc_q_x(x[i + 1]) << 16));
}

static void acc_load_layer(const float *w, const float *b, int n_in, int n_out,
                           u32 w_base, u32 b_base, int fw, int fb, int16_t *wq, int32_t *bq)
{
	const float sb = ldexpf(1.0f, fb);
	int i, j;
	for (j = 0; j < n_out; ++j) {
		const float *row = w + j * n_in;
		ACC_WR(ACC_W_PTR, ((u32)(j % acc_p) << 24) | (w_base + (u32)(j / acc_p) * n_in));
		for (i = 0; i < n_in; ++i) wq[j * n_in + i] = (int16_t)acc_q16i(row[i], fw);
		for (i = 0; i + 1 < n_in; i += 2)
			ACC_WR(ACC_W_DATA2, (u32)(uint16_t)wq[j * n_in + i] | ((u32)(uint16_t)wq[j * n_in + i + 1] << 16));
		if (i < n_in) ACC_WR(ACC_W_DATA, (uint16_t)wq[j * n_in + i]);
	}
	ACC_WR(ACC_B_PTR, b_base);
	for (j = 0; j < n_out; ++j) {
		bq[j] = acc_q(b[j], sb, 32);
		ACC_WR(ACC_B_DATA, (u32)bq[j]);
	}
}

static int acc_init(kann_t *ann)
{
	float *w1 = 0, *b1 = 0, *w2 = 0, *b2 = 0;
	u32 id, params, depth;
	int i, k;

	id = ACC_RD(ACC_ID);
	ACC_WR(ACC_SCRATCH, 0xA5A51234u);
	printf("[ACCEL] base 0x%08x, ID 0x%08x (0x4D4C5031 = V0-V2 hardware, 0x4D4C5032 = V3 hardware), SCRATCH 0x%08x (expect 0xA5A51234)\n",
	       (unsigned)ACC_BASE, (unsigned)id, (unsigned)ACC_RD(ACC_SCRATCH));
	if (id != 0x4D4C5031u && id != 0x4D4C5032u) return -1;
	params = ACC_RD(ACC_PARAMS);
	acc_p = (int)(params & 0xffu);
	depth = 1u << ((params >> 8) & 0xffu);
	printf("[ACCEL] %d MAC lanes, %u words per weight bank\n", acc_p, (unsigned)depth);

	for (i = k = 0; i < ann->n; ++i) {
		kad_node_t *p = ann->v[i];
		if (!kad_is_var(p)) continue;
		if (k == 0) w1 = p->x; else if (k == 1) b1 = p->x; else if (k == 2) w2 = p->x; else if (k == 3) b2 = p->x;
		++k;
	}
	if (k != 4 || kad_len(ann->v[1]) != N_H * N_IN) return -2;

	acc_w2_base = (u32)((N_H + acc_p - 1) / acc_p) * N_IN;
	if (acc_w2_base + (u32)((N_OUT + acc_p - 1) / acc_p) * N_H > depth) return -3;

	acc_load_layer(w1, b1, N_IN, N_H, 0, 0, FW1, F_X + FW1, acc_w1q, acc_b1q);
	acc_load_layer(w2, b2, N_H, N_OUT, acc_w2_base, B2_BASE, FW2, FH + FW2, acc_w2q, acc_b2q);
	acc_w1 = w1;
	return 0;
}

static void acc_hidden_raw(const float *x, float *out)
{
	const float s = 1.0f / (float)(1 << F_OUT);
	int j;
	acc_load_input(x);
	ACC_WR(ACC_CFG, 0);
	ACC_WR(ACC_N_IN, N_IN);
	ACC_WR(ACC_N_OUT, N_H);
	ACC_WR(ACC_W_BASE, 0);
	ACC_WR(ACC_B_BASE, 0);
	ACC_WR(ACC_SHIFT, SH_RAW);
	acc_run();
	ACC_WR(ACC_R_PTR, 0);
	for (j = 0; j < N_H; ++j) out[j] = (float)(int32_t)ACC_RD(ACC_R_DATA) * s;
}

static const float *acc_logits(const float *x)
{
	static float z[N_OUT];
	const float s = 1.0f / (float)(1 << F_OUT);
	int j;
	acc_load_input(x);
	ACC_WR(ACC_CFG, CFG_RELU | CFG_BIAS | CFG_DST_H);
	ACC_WR(ACC_N_IN, N_IN);
	ACC_WR(ACC_N_OUT, N_H);
	ACC_WR(ACC_W_BASE, 0);
	ACC_WR(ACC_B_BASE, 0);
	ACC_WR(ACC_SHIFT, SH_H);
	acc_run();
	ACC_WR(ACC_CFG, CFG_BIAS | CFG_SRC_H);
	ACC_WR(ACC_N_IN, N_H);
	ACC_WR(ACC_N_OUT, N_OUT);
	ACC_WR(ACC_W_BASE, acc_w2_base);
	ACC_WR(ACC_B_BASE, B2_BASE);
	ACC_WR(ACC_SHIFT, SH_Z);
	acc_run();
	ACC_WR(ACC_R_PTR, 0);
	for (j = 0; j < N_OUT; ++j) z[j] = (float)(int32_t)ACC_RD(ACC_R_DATA) * s;
	return z;
}

static void acc_logits_raw(const float *x, int32_t *z)
{
	int j;
	acc_logits(x);
	ACC_WR(ACC_R_PTR, 0);
	for (j = 0; j < N_OUT; ++j) z[j] = (int32_t)ACC_RD(ACC_R_DATA);
}

static int64_t q_wrap48(int64_t v) { return (int64_t)((uint64_t)v << 16) >> 16; }
static int32_t q_finish(int64_t acc, int relu, int shift, int bits)
{
	int64_t hi = ((int64_t)1 << (bits - 1)) - 1, lo = -hi - 1;
	if (relu && acc < 0) acc = 0;
	if (shift > 0) acc = q_wrap48(acc + ((int64_t)1 << (shift - 1))) >> shift;
	return (int32_t)(acc > hi ? hi : acc < lo ? lo : acc);
}
static void q_model(const float *x, int32_t *z)
{
	int16_t xq[N_IN], h[N_H];
	int i, j;
	for (i = 0; i < N_IN; ++i) xq[i] = (int16_t)acc_q_x(x[i]);
	for (j = 0; j < N_H; ++j) {
		int64_t acc = 0;
		for (i = 0; i < N_IN; ++i) acc = q_wrap48(acc + (int64_t)acc_w1q[j * N_IN + i] * xq[i]);
		h[j] = (int16_t)q_finish(q_wrap48(acc + acc_b1q[j]), 1, SH_H, 16);
	}
	for (j = 0; j < N_OUT; ++j) {
		int64_t acc = 0;
		for (i = 0; i < N_H; ++i) acc = q_wrap48(acc + (int64_t)acc_w2q[j * N_H + i] * h[i]);
		z[j] = q_finish(q_wrap48(acc + acc_b2q[j]), 0, SH_Z, 32);
	}
}

static int acc_exact_check(float **xs, int n)
{
	int k, j, bad = 0, badimg = 0, diffpred = 0;
	for (k = 0; k < n; ++k) {
		int32_t zh[N_OUT], zs[N_OUT];
		int ah = 0, as = 0, b0 = bad;
		acc_logits_raw(xs[k], zh);
		q_model(xs[k], zs);
		for (j = 0; j < N_OUT; ++j) {
			if (zh[j] != zs[j]) ++bad;
			if (zh[j] > zh[ah]) ah = j;
			if (zs[j] > zs[as]) as = j;
		}
		if (bad != b0) ++badimg;
		if (ah != as) ++diffpred;
	}
	printf("[EXACT] %d images, %d logits: %d mismatches (%d images), %d different predictions\n",
	       n, n * N_OUT, bad, badimg, diffpred);
	return bad;
}

static int acc_cmul_hook(kad_node_t *p, int action)
{
	if (action == KAD_FORWARD && p->n_child == 2 && p->child[1]->x == acc_w1
	    && kad_len(p->child[0]) == N_IN && kad_len(p) == N_H) {
		acc_hidden_raw(p->child[0]->x, p->x);
		return 0;
	}
	return acc_cmul_sw(p, action);
}

static void acc_install_hook(kann_t *ann)
{
	int i;
	for (i = 0; i < ann->n; ++i)
		if (ann->v[i]->n_child && kad_op_name[ann->v[i]->op] && strcmp(kad_op_name[ann->v[i]->op], "cmul") == 0) {
			acc_cmul_op = ann->v[i]->op;
			break;
		}
	if (acc_cmul_op < 0) return;
	acc_cmul_sw = kad_op_list[acc_cmul_op];
	kad_op_list[acc_cmul_op] = acc_cmul_hook;
}

static void acc_uninstall_hook(void)
{
	if (acc_cmul_op >= 0) kad_op_list[acc_cmul_op] = acc_cmul_sw;
	acc_cmul_op = -1;
}

static void acc_breakdown(float **xs, int n)
{
	unsigned long long t0, t, wr, rd, cv = 0, ld = 0, ldc = 0, c1 = 0, r1 = 0, c2 = 0, r2 = 0, rb = 0, tot = 0;
	unsigned long long cvmin = ~0ull, cvmax = 0;
	u32 sink = 0, core1 = 0, core2 = 0, polls1 = 0, polls2 = 0;
	int i, k;
	t0 = ece695r_timer_read();
	for (i = 0; i < 1000; ++i) ACC_WR(ACC_SCRATCH, (u32)i);
	wr = ece695r_timer_read() - t0;
	t0 = ece695r_timer_read();
	for (i = 0; i < 1000; ++i) sink += ACC_RD(ACC_SCRATCH);
	rd = ece695r_timer_read() - t0;
	for (k = 0; k < n; ++k) {
		const float *x = xs[k];
		unsigned long long tk = ece695r_timer_read();
		Xil_DCacheFlushRange((UINTPTR)x, N_IN * sizeof(float));
		t0 = ece695r_timer_read();
		acc_load_input(x);
		ldc += ece695r_timer_read() - t0;
		t0 = ece695r_timer_read();
		for (i = 0; i < N_IN; ++i) sink += acc_q_x(x[i]);
		t = ece695r_timer_read() - t0;
		cv += t; if (t < cvmin) cvmin = t; if (t > cvmax) cvmax = t;
		t0 = ece695r_timer_read();
		acc_load_input(x);
		ld += ece695r_timer_read() - t0;
		t0 = ece695r_timer_read();
		ACC_WR(ACC_CFG, CFG_RELU | CFG_BIAS | CFG_DST_H);
		ACC_WR(ACC_N_IN, N_IN);
		ACC_WR(ACC_N_OUT, N_H);
		ACC_WR(ACC_W_BASE, 0);
		ACC_WR(ACC_B_BASE, 0);
		ACC_WR(ACC_SHIFT, SH_H);
		c1 += ece695r_timer_read() - t0;
		t0 = ece695r_timer_read();
		ACC_WR(ACC_CTRL, 1);
		while ((ACC_RD(ACC_STATUS) & 2u) == 0) ++polls1;
		r1 += ece695r_timer_read() - t0;
		core1 += ACC_RD(ACC_CYCLES);
		t0 = ece695r_timer_read();
		ACC_WR(ACC_CFG, CFG_BIAS | CFG_SRC_H);
		ACC_WR(ACC_N_IN, N_H);
		ACC_WR(ACC_N_OUT, N_OUT);
		ACC_WR(ACC_W_BASE, acc_w2_base);
		ACC_WR(ACC_B_BASE, B2_BASE);
		ACC_WR(ACC_SHIFT, SH_Z);
		c2 += ece695r_timer_read() - t0;
		t0 = ece695r_timer_read();
		ACC_WR(ACC_CTRL, 1);
		while ((ACC_RD(ACC_STATUS) & 2u) == 0) ++polls2;
		r2 += ece695r_timer_read() - t0;
		core2 += ACC_RD(ACC_CYCLES);
		t0 = ece695r_timer_read();
		ACC_WR(ACC_R_PTR, 0);
		for (i = 0; i < N_OUT; ++i) sink += ACC_RD(ACC_R_DATA);
		rb += ece695r_timer_read() - t0;
		tot += ece695r_timer_read() - tk;
	}
	acc_core1 = core1 / n;
	acc_core2 = core2 / n;
	printf("[BREAK] one AXI write %llu cycles, one AXI read %llu cycles (avg of 1000, back to back)\n", wr / 1000, rd / 1000);
	printf("[BREAK] per image, avg of %d images (each part timed separately):\n", n);
	printf("[BREAK]   784 pixel conversions only            %8llu  (min %llu, max %llu)\n", cv / n, cvmin, cvmax);
	printf("[BREAK]   input load, image not in D-cache     %8llu\n", ldc / n);
	printf("[BREAK]   input load, image in D-cache         %8llu  (difference = DDR cache misses)\n", ld / n);
	printf("[BREAK]   layer 1 config (6 writes)             %8llu\n", c1 / n);
	printf("[BREAK]   layer 1 start + wait                  %8llu  (core %u, %u status polls)\n", r1 / n, (unsigned)acc_core1, (unsigned)(polls1 / n));
	printf("[BREAK]   layer 2 config (6 writes)             %8llu\n", c2 / n);
	printf("[BREAK]   layer 2 start + wait                  %8llu  (core %u, %u status polls)\n", r2 / n, (unsigned)acc_core2, (unsigned)(polls2 / n));
	printf("[BREAK]   read 10 results (1 write + 10 reads)  %8llu\n", rb / n);
	printf("[BREAK]   sum: cold load + configs + runs + read %8llu  (compare with the timed loop)\n", (ldc + c1 + r1 + c2 + r2 + rb) / n);
	printf("[BREAK]   whole sequence, timed end to end     %8llu  (includes the extra passes)\n", tot / n);
	printf("[BREAK] (checksum %u)\n", (unsigned)sink);
}

static void acc_self_check(const float *x)
{
	float hw[N_H], sw, d, dmax = 0;
	int i, j;
	acc_hidden_raw(x, hw);
	for (j = 0; j < N_H; ++j) {
		sw = 0;
		for (i = 0; i < N_IN; ++i) sw += acc_w1[j * N_IN + i] * x[i];
		d = fabsf(hw[j] - sw);
		if (d > dmax) dmax = d;
	}
	printf("[ACCEL] self-check image 0: max |hw - sw| over 64 hidden sums = %.6f (expect < 0.01), core cycles %u\n",
	       dmax, (unsigned)ACC_RD(ACC_CYCLES));
}
#endif

#if ECE695R && ACCEL_MODE == 2
#define APPLY(ann, x) acc_logits(x)
#else
#define APPLY(ann, x) kann_apply1((ann), (x))
#endif

#define FAST_PARSE 2

#if FAST_PARSE
#define FP_SLOTS 1024
static struct { char s[16]; unsigned char len; float v; } fp_tab[FP_SLOTS];

static float fp_value(const char *t, int len)
{
	unsigned h = 2166136261u;
	int i;
	if (len == 1 && t[0] == '0') return 0.0f;
	for (i = 0; i < len; ++i) h = (h ^ (unsigned char)t[i]) * 16777619u;
	for (h &= FP_SLOTS - 1; ; h = (h + 1) & (FP_SLOTS - 1)) {
		if (fp_tab[h].len == 0) {
			char tmp[64];
			if (len > 15 || len > (int)sizeof tmp - 1) {
				memcpy(tmp, t, (size_t)(len < 63 ? len : 63)); tmp[len < 63 ? len : 63] = 0;
				return (float)strtod(tmp, 0);
			}
			memcpy(fp_tab[h].s, t, (size_t)len);
			fp_tab[h].s[len] = 0;
			fp_tab[h].len = (unsigned char)len;
			fp_tab[h].v = (float)strtod(fp_tab[h].s, 0);
			return fp_tab[h].v;
		}
		if (fp_tab[h].len == len && memcmp(fp_tab[h].s, t, (size_t)len) == 0)
			return fp_tab[h].v;
	}
}

static char *fp_strndup(const char *s, int n)
{
	char *p = (char *)malloc((size_t)n + 1);
	memcpy(p, s, (size_t)n);
	p[n] = 0;
	return p;
}

static kann_data_t *fast_data_read(const char *buf, size_t size)
{
	kann_data_t *d = (kann_data_t *)calloc(1, sizeof(kann_data_t));
	const char *p = buf, *end = buf + size;
	int m_row = 0, m_grp = 0, grp_size = 0;

	while (p < end) {
		const char *eol = (const char *)memchr(p, '\n', (size_t)(end - p));
		const char *q, *st;
		int k;
		if (!eol) eol = end;
		if (p[0] == '#') {
			for (q = p, k = 0; q < eol; ++q) if (*q == '\t') ++k;
			if (k > 0) {
				d->n_col = k;
				d->cname = (char **)malloc(d->n_col * sizeof(char *));
				for (q = p, k = 0, st = p; q <= eol; ++q)
					if (q == eol || *q == '\t') {
						if (k > 0) d->cname[k - 1] = fp_strndup(st, (int)(q - st));
						++k, st = q + 1;
					}
			}
		} else if (eol == p) {
			if (d->n_grp == m_grp) {
				m_grp = m_grp ? m_grp << 1 : 8;
				d->grp = (int *)realloc(d->grp, m_grp * sizeof(int));
			}
			d->grp[d->n_grp++] = grp_size;
			grp_size = 0;
		} else {
			float *x;
			for (q = p, k = 0; q < eol; ++q) if (*q == '\t') ++k;
			if (d->n_col == 0) d->n_col = k;
			if (k == d->n_col) {
				if (d->n_row == m_row) {
					m_row = m_row ? m_row << 1 : 8;
					d->x = (float **)realloc(d->x, m_row * sizeof(float *));
					d->rname = (char **)realloc(d->rname, m_row * sizeof(char *));
				}
				x = d->x[d->n_row] = (float *)malloc(d->n_col * sizeof(float));
				for (q = p, k = 0, st = p; q <= eol; ++q)
					if (q == eol || *q == '\t') {
						if (k == 0) d->rname[d->n_row] = fp_strndup(st, (int)(q - st));
						else x[k - 1] = fp_value(st, (int)(q - st));
						++k, st = q + 1;
					}
				++d->n_row, ++grp_size;
			}
		}
		p = eol + 1;
	}
	if (d->n_grp == m_grp) {
		m_grp = m_grp ? m_grp << 1 : 8;
		d->grp = (int *)realloc(d->grp, m_grp * sizeof(int));
	}
	d->grp[d->n_grp++] = grp_size;
	d->x = (float **)realloc(d->x, d->n_row * sizeof(float *));
	d->rname = (char **)realloc(d->rname, d->n_row * sizeof(char *));
	d->grp = (int *)realloc(d->grp, d->n_grp * sizeof(int));
	return d;
}

#if FAST_PARSE == 2
#include <stdint.h>
static struct { char s[16]; unsigned char len; float v; } fp2_tab[256];
static const uint32_t fp2_p10[8] = { 1u, 10u, 100u, 1000u, 10000u, 100000u, 1000000u, 10000000u };

static float fp2_slow(const char *t, int len)
{
	char tmp[64];
	if (len > 63) len = 63;
	memcpy(tmp, t, (size_t)len);
	tmp[len] = 0;
	return (float)strtod(tmp, 0);
}

static float fp2_value(const char *t, int len, uint32_t m, int nd, int ok)
{
	uint32_t k;
	if (!ok || len > 15) return fp2_slow(t, len);
	k = (m * 255u + fp2_p10[nd] / 2u) / fp2_p10[nd];
	if (k > 255u) return fp2_slow(t, len);
	if (fp2_tab[k].len == 0) {
		memcpy(fp2_tab[k].s, t, (size_t)len);
		fp2_tab[k].s[len] = 0;
		fp2_tab[k].len = (unsigned char)len;
		fp2_tab[k].v = (float)strtod(fp2_tab[k].s, 0);
		return fp2_tab[k].v;
	}
	if (fp2_tab[k].len == len && memcmp(fp2_tab[k].s, t, (size_t)len) == 0)
		return fp2_tab[k].v;
	return fp2_slow(t, len);
}

static kann_data_t *fast_data_read2(const char *buf, size_t size)
{
	const char *p = buf, *end = buf + size;
	kann_data_t *d;
	int m_row = 0, m_grp = 0, grp_size = 0;

	if (size == 0 || p[0] != '#') return fast_data_read(buf, size);
	d = (kann_data_t *)calloc(1, sizeof(kann_data_t));
	{
		int k = 0;
		while (p < end && *p != '\n') if (*p++ == '\t') ++k;
		if (k == 0) { free(d); return fast_data_read(buf, size); }
		d->n_col = k;
		if (p < end) ++p;
	}

	while (p < end) {
		if (*p == '\n') {
			if (d->n_grp == m_grp) {
				m_grp = m_grp ? m_grp << 1 : 8;
				d->grp = (int *)realloc(d->grp, m_grp * sizeof(int));
			}
			d->grp[d->n_grp++] = grp_size;
			grp_size = 0;
			++p;
			continue;
		}
		if (*p == '#') {
			while (p < end && *p != '\n') ++p;
			if (p < end) ++p;
			continue;
		}
		{
			const char *st = p;
			float *x;
			char *name;
			int k = 0, n_col = d->n_col;
			while (p < end && *p != '\t' && *p != '\n') ++p;
			name = (char *)malloc((size_t)(p - st) + 1);
			memcpy(name, st, (size_t)(p - st));
			name[p - st] = 0;
			x = (float *)malloc(n_col * sizeof(float));
			while (p < end && *p == '\t') {
				const char *t = ++p;
				char c;
				if (p < end && *p == '0' && (p + 1 == end || p[1] == '\t' || p[1] == '\n')) {
					if (k < n_col) x[k] = 0.0f;
					++p;
				} else {
					uint32_t mm = 0;
					int nd = 0, dot = 0, ok = 1, nm = 0;
					while (p < end && (c = *p) != '\t' && c != '\n') {
						if (c >= '0' && c <= '9') {
							if (nm < 8 && (!dot || nd < 7)) { mm = mm * 10u + (uint32_t)(c - '0'); ++nm; if (dot) ++nd; }
						} else if (c == '.' && !dot) dot = 1;
						else ok = 0;
						++p;
					}
					if (nm == 0 || mm > 10000000u) ok = 0;
					if (k < n_col) x[k] = fp2_value(t, (int)(p - t), mm, nd, ok);
				}
				++k;
			}
			if (p < end) ++p;
			if (k == n_col) {
				if (d->n_row == m_row) {
					m_row = m_row ? m_row << 1 : 8;
					d->x = (float **)realloc(d->x, m_row * sizeof(float *));
					d->rname = (char **)realloc(d->rname, m_row * sizeof(char *));
				}
				d->x[d->n_row] = x;
				d->rname[d->n_row] = name;
				++d->n_row, ++grp_size;
			} else {
				free(x);
				free(name);
			}
		}
	}
	if (d->n_grp == m_grp) {
		m_grp = m_grp ? m_grp << 1 : 8;
		d->grp = (int *)realloc(d->grp, m_grp * sizeof(int));
	}
	d->grp[d->n_grp++] = grp_size;
	d->x = (float **)realloc(d->x, d->n_row * sizeof(float *));
	d->rname = (char **)realloc(d->rname, d->n_row * sizeof(char *));
	d->grp = (int *)realloc(d->grp, d->n_grp * sizeof(int));
	return d;
}
#endif
#endif

static kann_t *model_gen(int n_in, int n_out, int loss_type, int n_h_layers, int n_h_neurons, float h_dropout)
{
	int i;
	kad_node_t *t;
	t = kann_layer_input(n_in);
	for (i = 0; i < n_h_layers; ++i)
		t = kann_layer_dropout(kad_relu(kann_layer_dense(t, n_h_neurons)), h_dropout);
	return kann_new(kann_layer_cost(t, n_out, loss_type), 0);
}

#ifndef LOOP_PRINTF
#define LOOP_PRINTF printf
#endif

int main(int argc, char *argv[])
{
	int max_epoch = 50, mini_size = 64, max_drop_streak = 10, loss_type = KANN_C_CEB;
	int i, j, c, n_h_neurons = 64, n_h_layers = 1, seed = 11, n_threads = 1;
	kann_data_t *in = 0;
	kann_t *ann = 0;
	char *out_fn = 0, *in_fn = 0;
	float lr = 0.001f, frac_val = 0.1f, h_dropout = 0.0f;

#if ECE695R
	Xil_ICacheEnable();
	Xil_DCacheEnable();
#if UART_16550
	XUartNs550_SetBaud(STDOUT_BASEADDRESS, UART_CLK, UART_BAUD);
	XUartNs550_SetLineControlReg(STDOUT_BASEADDRESS, XUN_LCR_8_DATA_BITS);
	XUartNs550_WriteReg(STDOUT_BASEADDRESS, XUN_FCR_OFFSET,
	                    XUN_FIFO_ENABLE | XUN_FIFO_RX_RESET | XUN_FIFO_TX_RESET);
#endif

	unsigned long long t_begin, t_end;

	if (ece695r_timer_start() != XST_SUCCESS) {
		printf("[ERROR] Cannot start the AXI timer\n");
		return 1;
	}
	st_mark("timer started");
	video_clear();
	st_mark("video_clear (framebuffer)");

#else
	while ((c = getopt(argc, argv, "n:l:s:r:m:B:o:i:d:v:Mt:")) >= 0) {
		if (c == 'n') n_h_neurons = atoi(optarg);
		else if (c == 'l') n_h_layers = atoi(optarg);
		else if (c == 's') seed = atoi(optarg);
		else if (c == 'i') in_fn = optarg;
		else if (c == 'o') out_fn = optarg;
		else if (c == 'r') lr = atof(optarg);
		else if (c == 'm') max_epoch = atoi(optarg);
		else if (c == 'B') mini_size = atoi(optarg);
		else if (c == 'd') h_dropout = atof(optarg);
		else if (c == 'v') frac_val = atof(optarg);
		else if (c == 'M') loss_type = KANN_C_CEM;
		else if (c == 't') n_threads = atoi(optarg);
	}
	if (argc - optind < 1) {
		FILE *fp = stdout;
		fprintf(fp, "Usage: mlp [options] <in.knd> [truth.knd]\n");
		fprintf(fp, "Options:\n");
		fprintf(fp, "  Model construction:\n");
		fprintf(fp, "    -i FILE     read trained model from FILE []\n");
		fprintf(fp, "    -o FILE     save trained model to FILE []\n");
		fprintf(fp, "    -s INT      random seed [%d]\n", seed);
		fprintf(fp, "    -l INT      number of hidden layers [%d]\n", n_h_layers);
		fprintf(fp, "    -n INT      number of hidden neurons per layer [%d]\n", n_h_neurons);
		fprintf(fp, "    -d FLOAT    dropout at the hidden layer(s) [%g]\n", h_dropout);
		fprintf(fp, "    -M          use multi-class cross-entropy (binary by default)\n");
		fprintf(fp, "  Model training:\n");
		fprintf(fp, "    -r FLOAT    learning rate [%g]\n", lr);
		fprintf(fp, "    -m INT      max number of epochs [%d]\n", max_epoch);
		fprintf(fp, "    -B INT      mini-batch size [%d]\n", mini_size);
		fprintf(fp, "    -v FLOAT    fraction of data used for validation [%g]\n", frac_val);
		fprintf(fp, "    -t INT      number of threads [%d]\n", n_threads);
		return 1;
	}

	if (argc - optind == 1 && in_fn == 0) {
		fprintf(stderr, "ERROR: please specify a trained model with option '-i'.\n");
		return 1;
	}
#endif

	kad_trap_fe();
	kann_srand(seed);
#if ECE695R
	printf("[INFO] Loading the embedded model...\n");
	FILE *mp = fmemopen((void *)kan_file, kan_file_size, "rb");
	ann = kann_load_fp(mp);
	fclose(mp);
	st_mark("model loaded (kann_load_fp)");
	assert(kann_dim_in(ann) == 28 * 28);
#else
	if (in_fn) {
		printf("[INFO] Loading model from %s...\n", in_fn);
		ann = kann_load(in_fn);
		assert(kann_dim_in(ann) == 28 * 28);
	}
#endif
#if ECE695R
	printf("[INFO] Loading the embedded test images (%s parser)...\n",
	       FAST_PARSE == 2 ? "one-pass" : FAST_PARSE ? "fast" : "KANN");
#if FAST_PARSE == 2
	in = fast_data_read2((const char *)knd_file, knd_file_size);
#elif FAST_PARSE
	in = fast_data_read((const char *)knd_file, knd_file_size);
#else
	FILE *dp = fmemopen((void *)knd_file, knd_file_size, "r");
	in = kann_data_read_fp(dp);
	fclose(dp);
#endif
	st_mark("test images parsed (.knd)");
	assert(in->n_col == 28 * 28);
#else
	printf("[INFO] Loading test images from %s...\n", argv[optind]);
	in = kann_data_read(argv[optind]);
	assert(in->n_col == 28 * 28);
#endif

#if USE_HDMI_DISPLAY
	int image_row, image_col;
	int images_per_row = VIDEO_COLS;
	int images_per_col = VIDEO_ROWS;
	for (image_col = 0; image_col < images_per_col; image_col++) {
		for (image_row = 0; image_row < images_per_row; image_row++) {
			int image_index = (image_col * images_per_row) + image_row;
			if (image_index >= in->n_row) break;
			video_draw_digit(image_row, image_col, in->x[image_index]);
			video_draw_label(image_row, image_col, 0, 'L',
					in->rname[image_index][strlen(in->rname[image_index])-1] - '0',
					255, 255, 255);
		}
	}
	st_mark("digits + true labels drawn");
	video_show();
	st_mark("video_show (HDMI scanout on)");
#endif

	if (0) {
		kann_data_t *out;
		out = kann_data_read(argv[optind+1]);
		assert(in->n_row == out->n_row);
		if (ann) assert(kann_dim_out(ann) == out->n_col);
		else ann = model_gen(in->n_col, out->n_col, loss_type, n_h_layers, n_h_neurons, h_dropout);
		if (n_threads > 1) kann_mt(ann, n_threads, mini_size);
		kann_train_fnn1(ann, lr, mini_size, max_epoch, max_drop_streak, frac_val, in->n_row, in->x, out->x);
		if (out_fn) kann_save(out_fn, ann);
		kann_data_free(out);
	} else {
		int num_correct_classifications = 0;
		int n_out;
		unsigned long long t_a = 0, t_b = 0, t_c = 0, t_d = 0;
		(void)t_d;
		kann_switch(ann, 0);
		n_out = kann_dim_out(ann);
#if ECE695R && ACCEL_MODE
		{
			unsigned long long t_acc0 = ece695r_timer_read();
			int acc_rc = acc_init(ann);
			if (acc_rc != 0) {
				printf("[ERROR] accelerator init failed (%d)\n", acc_rc);
				return 1;
			}
			ece695r_timer_report("accelerator weight load", ece695r_timer_read() - t_acc0);
#if ACC_DIAG
			acc_self_check(in->x[0]);
			if (acc_exact_check(in->x, in->n_row < 100 ? in->n_row : 100) != 0)
				printf("[WARN] hardware and software model differ\n");
			acc_breakdown(in->x, in->n_row < 100 ? in->n_row : 100);
#endif
			printf("[INFO] ACCEL_MODE %d\n", ACCEL_MODE);
#if ACCEL_MODE == 1
			acc_install_hook(ann);
#endif
		}
#endif

		int number_of_images_to_process = (NUM_TEST_IMAGES < in->n_row)? NUM_TEST_IMAGES : in->n_row;
#if USE_HDMI_DISPLAY
		int number_of_images_on_screen = images_per_row * images_per_col;
		number_of_images_to_process = (number_of_images_to_process < number_of_images_on_screen)? number_of_images_to_process : number_of_images_on_screen;
#endif
		printf("[INFO] Starting classification of %d test images...\n", number_of_images_to_process);

		st_mark("inference setup (kann_switch, printf)");
		st_layers_install(ann);
#if ECE695R && ACCEL_MODE && UART_16550 && UART_TX_IRQ
		uart_tx_irq_init();
#endif
#if ECE695R
		t_begin = ece695r_timer_read();
#endif

#if USE_HDMI_DISPLAY
		for (image_col = 0; image_col < images_per_col; image_col++) {
			for (image_row = 0; image_row < images_per_row; image_row++) {
				const float *y;
				int image_index = (image_col * images_per_row) + image_row;
				if (number_of_images_to_process <= image_index) break;
				t_a = ST_NOW();
				y = APPLY(ann, in->x[image_index]);
				t_b = ST_NOW();
				st_loop[ST_LOOP_APPLY] += t_b - t_a;
				st_apply_sample(image_index, t_b - t_a);
				int golden = in->rname[image_index][strlen(in->rname[image_index])-1] - '0';
				int inferred = 0;
				float max = y[0];
				for (j = 1; j < n_out; j++) {
					if (y[j] > max) {
						inferred = j;
						max = y[j];
					}
				}
				if (golden == inferred) num_correct_classifications++;
				t_c = ST_NOW();
				st_loop[ST_LOOP_ARGMAX] += t_c - t_b;
				LOOP_PRINTF("[INFO] Image[%d] classified as %d (should be %d)\n", image_index, inferred, golden);
				t_d = ST_NOW();
				st_loop[ST_LOOP_PRINTF] += t_d - t_c;
				video_draw_label(image_row, image_col, 1, 'P', inferred,
						inferred != golden ? 255 : 0,
						inferred == golden ? 255 : 0, 0);
				st_loop[ST_LOOP_DRAW] += ST_NOW() - t_d;
			}
		}
#else
		for (i = 0; i < number_of_images_to_process; i++) {
			const float *y;
			t_a = ST_NOW();
			y = APPLY(ann, in->x[i]);
			t_b = ST_NOW();
			st_loop[ST_LOOP_APPLY] += t_b - t_a;
			st_apply_sample(i, t_b - t_a);
			int golden = in->rname[i][strlen(in->rname[i])-1] - '0';
			int inferred = 0;
			float max = y[0];
			for (j = 1; j < n_out; j++) {
				if (y[j] > max) {
					inferred = j;
					max = y[j];
				}
			}
			if (golden == inferred) num_correct_classifications++;
			t_c = ST_NOW();
			st_loop[ST_LOOP_ARGMAX] += t_c - t_b;
			LOOP_PRINTF("[INFO] Image[%d] classified as %d (should be %d)\n", i, inferred, golden);
			st_loop[ST_LOOP_PRINTF] += ST_NOW() - t_c;
		}
#endif

#if ECE695R && ACCEL_MODE && UART_16550 && UART_TX_IRQ
		unsigned long long t_drain = ece695r_timer_read();
		uart_tx_drain();
		t_drain = ece695r_timer_read() - t_drain;
		uart_tx_irq_off();
#endif
#if ECE695R
		t_end = ece695r_timer_read();
#endif
		st_mark("classification loop");
		st_layers_uninstall();
#if ECE695R && ACCEL_MODE == 1
		acc_uninstall_hook();
#endif
		printf("[RESULT] %d out of %d images (%0.2f%%) classified correctly\n", num_correct_classifications, number_of_images_to_process, (float) num_correct_classifications / (float) number_of_images_to_process * 100.0f);

		st_mark("accuracy printed");

#if ECE695R
		ece695r_timer_report("inference (whole loop)", t_end - t_begin);
		ece695r_timer_report("kann_apply1 only", st_loop[ST_LOOP_APPLY]);
		printf("[INFO] images timed: %d\n", number_of_images_to_process);
#if ACCEL_MODE && UART_16550 && UART_TX_IRQ
		printf("[UART] interrupt-driven loop output: %lu interrupts, final drain %llu cycles (%.3f ms)\n",
		       (unsigned long)txq_irqs, t_drain, (double)t_drain / 100000.0);
#endif
#if ACCEL_MODE
		{
			const double sw_cyc = 1533429.0;
			const double macs = 50816.0;
			double cyc = (double)st_loop[ST_LOOP_APPLY] / number_of_images_to_process;
			double core = (double)acc_core1 + (double)acc_core2;
			printf("[SUMMARY] accuracy                    %d/%d\n", num_correct_classifications, number_of_images_to_process);
			printf("[SUMMARY] inference cycles per image  %.0f  (%.1f us)\n", cyc, cyc / 100.0);
			printf("[SUMMARY] speedup vs -O2 software     %.1fx  (1,533,429 cycles per image)\n", sw_cyc / cyc);
			printf("[SUMMARY] MAC lanes P                 %d  (peak %d MACs per cycle)\n", acc_p, acc_p);
			if (core > 0)
				printf("[SUMMARY] core cycles, both layers    %.0f  (%.2f MACs per cycle, %.0f%% of peak)\n",
				       core, macs / core, 100.0 * macs / core / acc_p);
			printf("[SUMMARY] whole call                  %.2f MACs per cycle (%.1f%% of peak); software %.3f\n",
			       macs / cyc, 100.0 * macs / cyc / acc_p, macs / sw_cyc);
			if (core > 0)
				printf("[SUMMARY] core share of the call      %.1f%%  (the rest is CPU work and bus traffic)\n", 100.0 * core / cyc);
		}
#endif
		st_report_loop(t_end - t_begin, number_of_images_to_process);
		st_report_layers(st_loop[ST_LOOP_APPLY], number_of_images_to_process);
		st_report_stages(st_loop[ST_LOOP_APPLY], st_loop[ST_LOOP_ARGMAX], number_of_images_to_process);
#endif
		st_mark("timing reports printed");
	}

	kann_delete(ann);
	kann_data_free(in);
	st_mark("cleanup (kann_delete, data_free)");
	st_report_marks();
#if ECE695R
	Xil_DCacheDisable();
	Xil_ICacheDisable();
#endif
	return 0;
}
