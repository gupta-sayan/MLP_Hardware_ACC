/*
 * mlp_quant.h -- float to fixed-point conversion shared by the host
 * golden-vector generator and the MicroBlaze driver.
 *
 * Uses only single-precision operations that are exact in IEEE 754
 * (multiplying by a power of two, floorf, subtracting the floor, adding 1
 * to an integer below 2^24), so the PC and the MicroBlaze FPU produce the
 * same integers. No double arithmetic: the MicroBlaze FPU is single precision.
 */
#ifndef MLP_QUANT_H
#define MLP_QUANT_H

#include <stdint.h>
#include <math.h>

/* scale must be an exact power of two, e.g. 16384.0f for 14 fraction bits */
static inline int32_t quant_fixed_s(float v, float scale, int bits)
{
	float t = v * scale;              /* exact */
	float r = floorf(t);              /* exact */
	float lim = (float)((int64_t)1 << (bits - 1));
	if (t - r >= 0.5f) r += 1.0f;     /* round half up; exact (r < 2^24 here, else t is already integral) */
	if (r >= lim) return (int32_t)(((int64_t)1 << (bits - 1)) - 1);
	if (r < -lim) return (int32_t)(-((int64_t)1 << (bits - 1)));
	return (int32_t)r;
}

static inline int32_t quant_fixed(float v, int frac_bits, int bits)
{
	return quant_fixed_s(v, ldexpf(1.0f, frac_bits), bits);
}

#endif
