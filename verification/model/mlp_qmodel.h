/*
 * mlp_qmodel.h -- bit-exact C model of the MLP dense accelerator.
 *
 * This header is the single definition of the accelerator's arithmetic.
 * The RTL (accel/rtl/mlp_dense_core.v) must produce exactly the same
 * integers as dense_run() below; the testbench checks that on all 100
 * test images.
 *
 * Number formats (all two's complement):
 *   input x, hidden h  : int16, value = q * 2^-F
 *   weights            : int16, value = q * 2^-Fw   (one scale per layer)
 *   bias               : int32, already at the accumulator scale
 *   accumulator        : 48-bit signed (only ~40 bits are ever used)
 *
 * One "run" computes, for neurons j = 0 .. n_out-1:
 *     acc  = sum_i w[j][i] * x[i]            (exact, 48-bit)
 *     acc += bias[j]                          (if bias_en)
 *     acc  = max(acc, 0)                      (if relu_en)
 *     y    = round_shift(acc, shift)          (arithmetic, round half up)
 *     out  = saturate(y, 16 or 32 bits)       (16 when writing the hidden buffer)
 */
#ifndef MLP_QMODEL_H
#define MLP_QMODEL_H

#include <stdint.h>

#define ACC_BITS 48

static inline int64_t wrap48(int64_t v)
{
	/* keep the low 48 bits, sign-extended: what the RTL register holds */
	return (int64_t)((uint64_t)v << (64 - ACC_BITS)) >> (64 - ACC_BITS);
}

static inline int64_t round_shift(int64_t v, int shift)
{
	if (shift <= 0) return v;
	return wrap48(v + ((int64_t)1 << (shift - 1))) >> shift;
}

static inline int32_t sat_bits(int64_t v, int bits)
{
	int64_t hi = ((int64_t)1 << (bits - 1)) - 1, lo = -hi - 1;
	return (int32_t)(v > hi ? hi : v < lo ? lo : v);
}

/* w is row-major [n_out][n_in]; out has n_out entries */
static inline void dense_run(int n_in, int n_out, const int16_t *w, const int16_t *x,
                             const int32_t *bias, int bias_en, int relu_en,
                             int shift, int out_bits, int32_t *out)
{
	int i, j;
	for (j = 0; j < n_out; ++j) {
		int64_t acc = 0;
		for (i = 0; i < n_in; ++i)
			acc = wrap48(acc + (int64_t)w[j * n_in + i] * x[i]);
		if (bias_en) acc = wrap48(acc + bias[j]);
		if (relu_en && acc < 0) acc = 0;
		out[j] = sat_bits(round_shift(acc, shift), out_bits);
	}
}

#endif
