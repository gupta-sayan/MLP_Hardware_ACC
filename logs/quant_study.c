#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "kann/kann.h"
#include "kann/kann_data.h"

/* Round x to a signed fixed-point grid with the given scale and bit width. */
static float fq(float x, float scale, int bits)
{
	float qmax = (float)((1 << (bits - 1)) - 1);
	float q = roundf(x / scale);
	if (q > qmax) q = qmax;
	if (q < -qmax) q = -qmax;
	return q * scale;
}

/* Quantize every trainable tensor in place, one scale per tensor. */
static void quantize_weights(kann_t *ann, int bits)
{
	int i, j;
	for (i = 0; i < ann->n; ++i) {
		kad_node_t *p = ann->v[i];
		int n;
		float amax = 0.0f, scale;
		if (!kad_is_var(p)) continue;
		n = kad_len(p);
		for (j = 0; j < n; ++j)
			if (fabsf(p->x[j]) > amax) amax = fabsf(p->x[j]);
		if (amax == 0.0f) continue;
		scale = amax / (float)((1 << (bits - 1)) - 1);
		for (j = 0; j < n; ++j) p->x[j] = fq(p->x[j], scale, bits);
	}
}

static int argmax(const float *y, int n)
{
	int j, k = 0;
	for (j = 1; j < n; ++j) if (y[j] > y[k]) k = j;   /* same rule as mlp.c */
	return k;
}

int main(int argc, char *argv[])
{
	/* bits = 32 means "no quantization" (the float reference) */
	const int bits_list[] = { 32, 16, 12, 8, 6, 4 };
	const int n_bits = sizeof(bits_list) / sizeof(bits_list[0]);
	kann_t *ann;
	kann_data_t *d;
	float *backup, **ref_y, *xq;
	int *ref_pred, n_var, n_out, i, j, b, in_q;

	if (argc < 3) {
		fprintf(stderr, "Usage: %s <model.kan> <data.knd>\n", argv[0]);
		return 1;
	}
	ann = kann_load(argv[1]);
	d = kann_data_read(argv[2]);
	kann_switch(ann, 0);                 /* inference: dropout bypassed */
	n_out = kann_dim_out(ann);
	n_var = kann_size_var(ann);
	backup = (float *)malloc(n_var * sizeof(float));
	memcpy(backup, ann->x, n_var * sizeof(float));
	xq = (float *)malloc(d->n_col * sizeof(float));
	ref_pred = (int *)malloc(d->n_row * sizeof(int));
	ref_y = (float **)malloc(d->n_row * sizeof(float *));

	printf("model %s: %d trainable floats, %d outputs; data: %d images x %d pixels\n",
	       argv[1], n_var, n_out, d->n_row, d->n_col);
	printf("%-6s %-10s %9s %14s %14s %16s\n", "bits", "input", "correct",
	       "agree w/ float", "min margin", "max |score diff|");

	for (in_q = 0; in_q <= 1; ++in_q) {
		for (b = 0; b < n_bits; ++b) {
			int bits = bits_list[b], correct = 0, agree = 0;
			float min_margin = 1e30f, max_diff = 0.0f;
			if (in_q && bits == 32) continue;
			memcpy(ann->x, backup, n_var * sizeof(float));
			if (bits < 32) quantize_weights(ann, bits);
			for (i = 0; i < d->n_row; ++i) {
				const float *y, *x = d->x[i];
				int pred, golden, top, second;
				if (in_q && bits < 32) {   /* pixels are in [0,1]: scale = 1/qmax */
					float s = 1.0f / (float)((1 << (bits - 1)) - 1);
					for (j = 0; j < d->n_col; ++j) xq[j] = fq(d->x[i][j], s, bits);
					x = xq;
				}
				y = kann_apply1(ann, (float *)x);
				pred = argmax(y, n_out);
				golden = d->rname[i][strlen(d->rname[i]) - 1] - '0';
				if (pred == golden) ++correct;
				/* margin between best and second-best score */
				top = pred; second = (top == 0) ? 1 : 0;
				for (j = 0; j < n_out; ++j) if (j != top && y[j] > y[second]) second = j;
				if (y[top] - y[second] < min_margin) min_margin = y[top] - y[second];
				if (bits == 32) {
					ref_pred[i] = pred;
					ref_y[i] = (float *)malloc(n_out * sizeof(float));
					memcpy(ref_y[i], y, n_out * sizeof(float));
				} else {
					for (j = 0; j < n_out; ++j)
						if (fabsf(y[j] - ref_y[i][j]) > max_diff) max_diff = fabsf(y[j] - ref_y[i][j]);
				}
				if (pred == ref_pred[i]) ++agree;
			}
			printf("%-6s %-10s %5d/%-3d %10d/%-3d %14.5f %16.6f\n",
			       bits == 32 ? "float" : (bits == 16 ? "int16" : bits == 12 ? "int12" : bits == 8 ? "int8" : bits == 6 ? "int6" : "int4"),
			       in_q ? "quantized" : "float", correct, d->n_row, agree, d->n_row,
			       min_margin, max_diff);
		}
	}
	memcpy(ann->x, backup, n_var * sizeof(float));
	for (i = 0; i < d->n_row; ++i) free(ref_y[i]);
	free(ref_y); free(ref_pred); free(xq); free(backup);
	kann_data_free(d);
	kann_delete(ann);
	return 0;
}

