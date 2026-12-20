/*
 * gen_golden.c -- host tool (PC, not MicroBlaze).
 *
 * Loads the real MLP model and the 100 test images with KANN, chooses the
 * fixed-point scales, runs the bit-exact accelerator model (mlp_qmodel.h)
 * in both operating modes, compares against the float network, and writes:
 *
 *   <out>/w1.hex  w2.hex          int16 weights, row-major [n_out][n_in]
 *   <out>/b1.hex  b2.hex          int32 biases at the accumulator scale
 *   <out>/x.hex                   int16 inputs, 100 x 784
 *   <out>/labels.hex              reference labels, 100 entries
 *   <out>/exp_raw.hex             mode R: hidden layer only, no bias/ReLU, 100 x 64 int32
 *   <out>/exp_h.hex               mode F step 1: hidden activations, 100 x 64 int16
 *   <out>/exp_z.hex               mode F step 2: output logits, 100 x 10 int32
 *   <out>/exp_pred.hex            mode F predicted class, 100 entries
 *   <out>/params.vh               scales and shifts for the testbench
 *   <out>/mlp_qparams.h           the same constants for the MicroBlaze driver
 *
 * Mode R (reference design): accelerator returns X * W1^T; KANN does the rest.
 * Mode F (fused design):     accelerator does both layers with bias and ReLU.
 *
 * Build: gcc -O2 -I software -I accel/model -o gen_golden accel/model/gen_golden.c \
 *            software/kann/kann.c software/kann/kautodiff.c software/kann/kann_data.c -lm
 * Run:   ./gen_golden software/mnist-mlp/src/mnist-mlp.kan software/ece695r/mnist-test-100.knd accel/golden
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "kann/kann.h"
#include "kann/kann_data.h"
#include "mlp_qmodel.h"
#include "mlp_quant.h"

#define N_IN  784
#define N_H   64
#define N_OUT 10
#define F_X   14   /* pixels are in [0,1]: 1.0 = 16384 exactly */
#define F_Z   16   /* logits returned at 2^-16 */
#define F_RAW 16   /* mode R raw dot products returned at 2^-16 */

/* largest fraction bit count with max|v| * 2^f still inside int16 */
static int frac_bits_for(float maxabs)
{
	int f = 0;
	while (f < 30 && maxabs * ldexpf(1.0f, f + 1) <= 32767.0f) ++f;
	return f;
}

static FILE *open_out(const char *dir, const char *name)
{
	char path[512];
	FILE *fp;
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	fp = fopen(path, "w");
	if (!fp) { perror(path); exit(1); }
	return fp;
}

static void put16(FILE *fp, int32_t v) { fprintf(fp, "%04x\n", (unsigned)(uint16_t)v); }
static void put32(FILE *fp, int32_t v) { fprintf(fp, "%08x\n", (unsigned)v); }

static int argmax_f(const float *y, int n) { int j, k = 0; for (j = 1; j < n; ++j) if (y[j] > y[k]) k = j; return k; }
static int argmax_i(const int32_t *y, int n) { int j, k = 0; for (j = 1; j < n; ++j) if (y[j] > y[k]) k = j; return k; }

int main(int argc, char *argv[])
{
	kann_t *ann;
	kann_data_t *d;
	float *W1 = 0, *B1 = 0, *W2 = 0, *B2 = 0;
	static int16_t w1q[N_H * N_IN], w2q[N_OUT * N_H], xq[N_IN];
	static int32_t b1q[N_H], b2q[N_OUT], zero_b[N_H];
	int i, j, k, n_img, fw1, fw2, fh, sh_raw, sh_h, sh_z;
	float m, bound;
	int ok_float = 0, ok_r = 0, ok_f = 0, agree_r = 0, agree_f = 0;
	double max_dlogit_r = 0, max_dlogit_f = 0;
	float max_hidden = 0;
	FILE *f_x, *f_lab, *f_raw, *f_h, *f_z, *f_pred, *fp;

	if (argc < 4) {
		fprintf(stderr, "Usage: %s <mnist-mlp.kan> <mnist-test-100.knd> <out_dir>\n", argv[0]);
		return 1;
	}
	ann = kann_load(argv[1]);
	d = kann_data_read(argv[2]);
	kann_switch(ann, 0);

	/* variables in graph order: W1 [64,784], b1 [64], W2 [10,64], b2 [10] */
	for (i = k = 0; i < ann->n; ++i) {
		kad_node_t *p = ann->v[i];
		if (!kad_is_var(p)) continue;
		if (k == 0) W1 = p->x; else if (k == 1) B1 = p->x; else if (k == 2) W2 = p->x; else if (k == 3) B2 = p->x;
		++k;
	}
	if (k != 4 || kad_len(ann->v[1]) != N_H * N_IN) { fprintf(stderr, "unexpected model layout\n"); return 1; }

	/* --- choose scales (data-independent: from the weights only) --- */
	for (m = 0, i = 0; i < N_H * N_IN; ++i) if (fabsf(W1[i]) > m) m = fabsf(W1[i]);
	fw1 = frac_bits_for(m);
	for (m = 0, i = 0; i < N_OUT * N_H; ++i) if (fabsf(W2[i]) > m) m = fabsf(W2[i]);
	fw2 = frac_bits_for(m);
	/* worst-case hidden activation with every pixel in [0,1]: sum|w| + |b| */
	for (bound = 0, j = 0; j < N_H; ++j) {
		float s = fabsf(B1[j]);
		for (i = 0; i < N_IN; ++i) s += fabsf(W1[j * N_IN + i]);
		if (s > bound) bound = s;
	}
	fh = frac_bits_for(bound);
	sh_raw = F_X + fw1 - F_RAW;
	sh_h = F_X + fw1 - fh;
	sh_z = fh + fw2 - F_Z;
	printf("scales: F_X=%d Fw1=%d (max|W1| bound) Fh=%d (hidden bound %.3f) Fw2=%d F_Z=%d\n",
	       F_X, fw1, fh, bound, fw2, F_Z);
	printf("shifts: mode R %d, mode F hidden %d, mode F output %d\n", sh_raw, sh_h, sh_z);
	if (sh_raw < 0 || sh_h < 0 || sh_z < 0) { fprintf(stderr, "negative shift: adjust F_RAW/F_Z\n"); return 1; }

	/* --- quantize parameters --- */
	for (i = 0; i < N_H * N_IN; ++i) w1q[i] = (int16_t)quant_fixed(W1[i], fw1, 16);
	for (i = 0; i < N_OUT * N_H; ++i) w2q[i] = (int16_t)quant_fixed(W2[i], fw2, 16);
	for (j = 0; j < N_H; ++j) b1q[j] = quant_fixed(B1[j], F_X + fw1, 32);
	for (j = 0; j < N_OUT; ++j) b2q[j] = quant_fixed(B2[j], fh + fw2, 32);

	fp = open_out(argv[3], "w1.hex"); for (i = 0; i < N_H * N_IN; ++i) put16(fp, w1q[i]); fclose(fp);
	fp = open_out(argv[3], "w2.hex"); for (i = 0; i < N_OUT * N_H; ++i) put16(fp, w2q[i]); fclose(fp);
	fp = open_out(argv[3], "b1.hex"); for (j = 0; j < N_H; ++j) put32(fp, b1q[j]); fclose(fp);
	fp = open_out(argv[3], "b2.hex"); for (j = 0; j < N_OUT; ++j) put32(fp, b2q[j]); fclose(fp);

	f_x = open_out(argv[3], "x.hex"); f_lab = open_out(argv[3], "labels.hex");
	f_raw = open_out(argv[3], "exp_raw.hex"); f_h = open_out(argv[3], "exp_h.hex");
	f_z = open_out(argv[3], "exp_z.hex"); f_pred = open_out(argv[3], "exp_pred.hex");

	n_img = d->n_row < 100 ? d->n_row : 100;
	for (k = 0; k < n_img; ++k) {
		int32_t raw[N_H], h32[N_H], z[N_OUT];
		int16_t h16[N_H];
		float hf[N_H], zf_r[N_OUT];
		const float *yf;
		float zf[N_OUT];
		int label = d->rname[k][strlen(d->rname[k]) - 1] - '0';
		int pf, pr, pq;

		/* float reference: KANN output (sigmoid scores) and the logits */
		yf = kann_apply1(ann, d->x[k]);
		pf = argmax_f(yf, N_OUT);
		{	/* float logits computed directly (sigmoid saturates to 1.0) */
			float hfl[N_H];
			for (j = 0; j < N_H; ++j) {
				float s = B1[j];
				for (i = 0; i < N_IN; ++i) s += W1[j * N_IN + i] * d->x[k][i];
				hfl[j] = s > 0 ? s : 0;
				if (hfl[j] > max_hidden) max_hidden = hfl[j];
			}
			for (j = 0; j < N_OUT; ++j) {
				float s = B2[j];
				for (i = 0; i < N_H; ++i) s += W2[j * N_H + i] * hfl[i];
				zf[j] = s;
			}
		}

		for (i = 0; i < N_IN; ++i) xq[i] = (int16_t)quant_fixed(d->x[k][i], F_X, 16);

		/* mode R: hardware hidden dot products, everything else in float */
		dense_run(N_IN, N_H, w1q, xq, zero_b, 0, 0, sh_raw, 32, raw);
		for (j = 0; j < N_H; ++j) {
			float a = ldexpf((float)raw[j], -F_RAW) + B1[j];
			hf[j] = a > 0 ? a : 0;
		}
		for (j = 0; j < N_OUT; ++j) {
			float s = B2[j];
			for (i = 0; i < N_H; ++i) s += W2[j * N_H + i] * hf[i];
			zf_r[j] = s;
		}
		pr = argmax_f(zf_r, N_OUT);

		/* mode F: both layers in fixed point */
		dense_run(N_IN, N_H, w1q, xq, b1q, 1, 1, sh_h, 16, h32);
		for (j = 0; j < N_H; ++j) h16[j] = (int16_t)h32[j];
		dense_run(N_H, N_OUT, w2q, h16, b2q, 1, 0, sh_z, 32, z);
		pq = argmax_i(z, N_OUT);

		ok_float += pf == label; ok_r += pr == label; ok_f += pq == label;
		agree_r += pr == pf; agree_f += pq == pf;
		for (j = 0; j < N_OUT; ++j) {
			double dr = fabs(zf_r[j] - zf[j]), dq = fabs(ldexp((double)z[j], -F_Z) - zf[j]);
			if (dr > max_dlogit_r) max_dlogit_r = dr;
			if (dq > max_dlogit_f) max_dlogit_f = dq;
		}

		for (i = 0; i < N_IN; ++i) put16(f_x, xq[i]);
		fprintf(f_lab, "%x\n", label);
		for (j = 0; j < N_H; ++j) put32(f_raw, raw[j]);
		for (j = 0; j < N_H; ++j) put16(f_h, h16[j]);
		for (j = 0; j < N_OUT; ++j) put32(f_z, z[j]);
		fprintf(f_pred, "%x\n", pq);
	}
	fclose(f_x); fclose(f_lab); fclose(f_raw); fclose(f_h); fclose(f_z); fclose(f_pred);

	fp = open_out(argv[3], "params.vh");
	fprintf(fp, "// generated by gen_golden.c -- do not edit\n");
	fprintf(fp, "localparam N_IMG = %d;\nlocalparam F_X = %d;\nlocalparam FW1 = %d;\nlocalparam FH = %d;\nlocalparam FW2 = %d;\n", n_img, F_X, fw1, fh, fw2);
	fprintf(fp, "localparam SH_RAW = %d;\nlocalparam SH_H = %d;\nlocalparam SH_Z = %d;\n", sh_raw, sh_h, sh_z);
	fclose(fp);

	fp = open_out(argv[3], "mlp_qparams.h");
	fprintf(fp, "/* generated by gen_golden.c from mnist-mlp.kan -- do not edit */\n#ifndef MLP_QPARAMS_H\n#define MLP_QPARAMS_H\n");
	fprintf(fp, "#define MLPQ_F_X   %d\n#define MLPQ_FW1   %d\n#define MLPQ_FH    %d\n#define MLPQ_FW2   %d\n#define MLPQ_F_Z   %d\n#define MLPQ_F_RAW %d\n", F_X, fw1, fh, fw2, F_Z, F_RAW);
	fprintf(fp, "#define MLPQ_SH_RAW %d\n#define MLPQ_SH_H   %d\n#define MLPQ_SH_Z   %d\n#endif\n", sh_raw, sh_h, sh_z);
	fclose(fp);

	printf("images: %d, largest hidden activation seen %.3f (bound used for Fh: %.3f)\n", n_img, max_hidden, bound);
	printf("float KANN        : %3d/%d correct\n", ok_float, n_img);
	printf("mode R (int16 hidden dot, rest float): %3d/%d correct, %3d/%d agree with float, max |logit diff| %.5f\n",
	       ok_r, n_img, agree_r, n_img, max_dlogit_r);
	printf("mode F (both layers fixed point)     : %3d/%d correct, %3d/%d agree with float, max |logit diff| %.5f\n",
	       ok_f, n_img, agree_f, n_img, max_dlogit_f);

	kann_data_free(d);
	kann_delete(ann);
	return 0;
}
