/*
 * gen_random.c -- random corner-case vectors for the dense core.
 *
 * The MNIST data never saturates and never exercises every flag
 * combination. This generator makes NT small random runs with extreme
 * values (+-32767, -32768, large biases), random shifts 0..40, all
 * relu/bias/src/dst combinations, and computes the expected results with
 * the same bit-exact model (mlp_qmodel.h).
 *
 * Output (in <out_dir>): rnd_cfg.hex  one line per test: n_in n_out shift flags
 *                        rnd_w.hex rnd_x.hex rnd_b.hex rnd_exp.hex (concatenated per test)
 */
#include <stdio.h>
#include <stdlib.h>
#include "mlp_qmodel.h"

#define NT 200

static uint32_t rs = 12345u;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }

static int16_t r16(void)
{
	switch (rnd() % 8) {
	case 0: return 32767;
	case 1: return -32768;
	case 2: return 0;
	default: return (int16_t)(rnd() & 0xffff);
	}
}

int main(int argc, char *argv[])
{
	char path[512];
	FILE *fc, *fw, *fx, *fb, *fe;
	int t, i, j;
	if (argc < 2) { fprintf(stderr, "Usage: %s <out_dir>\n", argv[0]); return 1; }
#define OPEN(fp, name) do { snprintf(path, sizeof path, "%s/%s", argv[1], name); fp = fopen(path, "w"); if (!fp) { perror(path); return 1; } } while (0)
	OPEN(fc, "rnd_cfg.hex"); OPEN(fw, "rnd_w.hex"); OPEN(fx, "rnd_x.hex"); OPEN(fb, "rnd_b.hex"); OPEN(fe, "rnd_exp.hex");
	for (t = 0; t < NT; ++t) {
		int n_in = 1 + rnd() % 64, n_out = 1 + rnd() % 40, shift = rnd() % 41;
		int relu = rnd() & 1, bias = (rnd() >> 1) & 1, dst_h = (rnd() >> 2) & 1;
		static int16_t w[64 * 40], x[64];
		static int32_t b[40], y[40];
		if (dst_h && n_out > 64) n_out = 64;
		for (i = 0; i < n_in * n_out; ++i) w[i] = r16();
		for (i = 0; i < n_in; ++i) x[i] = r16();
		for (j = 0; j < n_out; ++j) b[j] = (rnd() % 4 == 0) ? (int32_t)(rnd() | 0x80000000u) : (int32_t)rnd();
		dense_run(n_in, n_out, w, x, b, bias, relu, shift, dst_h ? 16 : 32, y);
		fprintf(fc, "%08x\n", (unsigned)(n_in | (n_out << 8) | (shift << 16) | (relu << 24) | (bias << 25) | (dst_h << 27)));
		for (i = 0; i < n_in * n_out; ++i) fprintf(fw, "%04x\n", (unsigned)(uint16_t)w[i]);
		for (i = 0; i < n_in; ++i) fprintf(fx, "%04x\n", (unsigned)(uint16_t)x[i]);
		for (j = 0; j < n_out; ++j) { fprintf(fb, "%08x\n", (unsigned)b[j]); fprintf(fe, "%08x\n", (unsigned)y[j]); }
	}
	fclose(fc); fclose(fw); fclose(fx); fclose(fb); fclose(fe);
	printf("%d random tests written\n", NT);
	return 0;
}
