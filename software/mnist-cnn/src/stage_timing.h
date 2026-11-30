
/*
 * stage_timing.h -- ECE 695SOC project: timestamps for every stage of the
 * MNIST programs (mlp.c and mnist-cnn.c).
 *
 * Three levels of timing, all read from the same 64-bit AXI timer that
 * ece695r_timer.h already uses (100 MHz, so 1 tick = 1 cycle = 10 ns):
 *
 *   1. Program stages   st_mark("name") stores an absolute timestamp.
 *                       st_report_marks() prints each timestamp and the
 *                       time since the previous one.
 *
 *   2. Per-image loop   ST_LOOP_* buckets split every pass of the
 *                       classification loop into network / argmax /
 *                       printf (UART) / HDMI label drawing.
 *
 *   3. Inside the net   st_layers_install() wraps KANN's operator table
 *                       (kad_op_list) so each graph node's forward pass is
 *                       timed: matmul, add, relu, conv2d, max2d, sigm, ...
 *                       No KANN source file is changed. Turn this off with
 *                       ST_PROFILE_LAYERS 0 to get numbers that compare
 *                       one-to-one with the earlier "kann_apply1 only"
 *                       baseline (the wrapper adds a few timer reads per
 *                       node; the report prints how much).
 *
 * Include this AFTER ece695r_timer.h and kann.h, and after ECE695R is set.
 * On the host (ECE695R=0) it falls back to clock_gettime() in nanoseconds,
 * so the same code can be checked on a PC.
 */
#ifndef STAGE_TIMING_H
#define STAGE_TIMING_H

#include <stdio.h>
#include <string.h>
#include "kann/kann.h"

#ifndef ST_PROFILE_LAYERS
#define ST_PROFILE_LAYERS 1
#endif

#if ECE695R
#define ST_NOW()   ece695r_timer_read()
#define ST_HZ      ((unsigned long long)ECE695R_TIMER_HZ)
#define ST_UNIT    "cycles"
#else
#include <time.h>
static unsigned long long st_now_host(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (unsigned long long)ts.tv_sec * 1000000000ULL + (unsigned long long)ts.tv_nsec;
}
#define ST_NOW()   st_now_host()
#define ST_HZ      1000000000ULL
#define ST_UNIT    "ns"
#endif

/* ticks -> microseconds, then printed as ms with 3 decimals */
static unsigned long long st_us(unsigned long long t) { return t / (ST_HZ / 1000000ULL); }
#define ST_MS_FMT "%6llu.%03llu"
#define ST_MS_ARG(t) (st_us(t) / 1000ULL), (st_us(t) % 1000ULL)

/* percentage with one decimal, integer math only */
#define ST_PCT_FMT "%3llu.%01llu%%"
#define ST_PCT_ARG(part, whole) \
	((whole) ? ((part) * 1000ULL / (whole)) / 10ULL : 0ULL), \
	((whole) ? ((part) * 1000ULL / (whole)) % 10ULL : 0ULL)

/* ------------------------------------------------------------------ */
/* 1. Program stages                                                    */
/* ------------------------------------------------------------------ */
#define ST_MAX_MARKS 16
static const char        *st_mark_name[ST_MAX_MARKS];
static unsigned long long st_mark_time[ST_MAX_MARKS];
static int                st_n_marks = 0;

static void st_mark(const char *name)
{
	if (st_n_marks < ST_MAX_MARKS) {
		st_mark_time[st_n_marks] = ST_NOW();
		st_mark_name[st_n_marks] = name;
		st_n_marks++;
	}
}

static void st_report_marks(void)
{
	int i;
	unsigned long long total;
	if (st_n_marks < 2) return;
	total = st_mark_time[st_n_marks - 1] - st_mark_time[0];
	printf("\n[STAGE] Program stages (timestamps are %s since the timer started)\n", ST_UNIT);
	printf("[STAGE] %-44s %15s %15s %13s %7s\n", "stage ends", "timestamp", "stage length", "stage ms", "share");
	for (i = 0; i < st_n_marks; i++) {
		unsigned long long d = i ? st_mark_time[i] - st_mark_time[i - 1] : 0;
		printf("[STAGE] %-44s %15llu %15llu " ST_MS_FMT " ms " ST_PCT_FMT "\n",
		       st_mark_name[i], st_mark_time[i], d, ST_MS_ARG(d), ST_PCT_ARG(d, total));
	}
	printf("[STAGE] %-44s %15s %15llu " ST_MS_FMT " ms\n", "TOTAL (first to last mark)", "", total, ST_MS_ARG(total));
}

/* ------------------------------------------------------------------ */
/* 2. Per-image loop buckets                                            */
/* ------------------------------------------------------------------ */
enum { ST_LOOP_APPLY = 0, ST_LOOP_ARGMAX, ST_LOOP_PRINTF, ST_LOOP_DRAW, ST_LOOP_N };
static const char *st_loop_name[ST_LOOP_N] = {
	"kann_apply1 (network)", "argmax + label check", "printf to UART", "HDMI label draw"
};
static unsigned long long st_loop[ST_LOOP_N];
static unsigned long long st_apply_min = ~0ULL, st_apply_max = 0;
static int                st_apply_min_img = -1, st_apply_max_img = -1;

static void st_apply_sample(int img, unsigned long long d)
{
	if (d < st_apply_min) { st_apply_min = d; st_apply_min_img = img; }
	if (d > st_apply_max) { st_apply_max = d; st_apply_max_img = img; }
}

static void st_report_loop(unsigned long long loop_total, int n_img)
{
	int i;
	unsigned long long sum = 0;
	printf("\n[LOOP] Classification loop, %d images (whole loop = %llu %s)\n", n_img, loop_total, ST_UNIT);
	printf("[LOOP] %-26s %15s %13s %13s %7s\n", "part", "total", "total ms", "per image", "share");
	for (i = 0; i < ST_LOOP_N; i++) {
		sum += st_loop[i];
		printf("[LOOP] %-26s %15llu " ST_MS_FMT " ms %13llu " ST_PCT_FMT "\n",
		       st_loop_name[i], st_loop[i], ST_MS_ARG(st_loop[i]),
		       n_img ? st_loop[i] / (unsigned long long)n_img : 0ULL, ST_PCT_ARG(st_loop[i], loop_total));
	}
	if (loop_total > sum) {
		unsigned long long r = loop_total - sum;
		printf("[LOOP] %-26s %15llu " ST_MS_FMT " ms %13llu " ST_PCT_FMT "\n",
		       "loop control + timer reads", r, ST_MS_ARG(r),
		       n_img ? r / (unsigned long long)n_img : 0ULL, ST_PCT_ARG(r, loop_total));
	}
	if (n_img > 0)
		printf("[LOOP] kann_apply1 per image: min %llu (image %d), max %llu (image %d), mean %llu %s\n",
		       st_apply_min, st_apply_min_img, st_apply_max, st_apply_max_img,
		       st_loop[ST_LOOP_APPLY] / (unsigned long long)n_img, ST_UNIT);
}

/* ------------------------------------------------------------------ */
/* 3. Inside the network: time each graph node's forward pass          */
/* ------------------------------------------------------------------ */
#define ST_MAX_NODES 64
static kad_op_f            st_orig_op[KAD_MAX_OP];
static kad_node_t         *st_node[ST_MAX_NODES];
static int                 st_node_idx[ST_MAX_NODES];  /* index in ann->v */
static unsigned long long  st_node_t[ST_MAX_NODES];
static unsigned long       st_node_calls[ST_MAX_NODES];
static int                 st_n_nodes = 0;
static int                 st_installed = 0;
static unsigned long long  st_timer_cost = 0;          /* one ST_NOW() pair */

static int st_op_wrapper(kad_node_t *p, int action)
{
	unsigned long long t0, dt;
	int ret, k;
	if (action != KAD_FORWARD) return st_orig_op[p->op](p, action);
	t0 = ST_NOW();
	ret = st_orig_op[p->op](p, action);
	dt = ST_NOW() - t0;
	for (k = 0; k < st_n_nodes; k++)
		if (st_node[k] == p) { st_node_t[k] += dt; st_node_calls[k]++; break; }
	return ret;
}

/* Swap every operator in kad_op_list for the timing wrapper. Call after the
   model is loaded and kann_switch() has been called, before the loop. */
static void st_layers_install(kann_t *ann)
{
	int i;
	unsigned long long a, b;
	if (!ST_PROFILE_LAYERS || st_installed) return;
	st_n_nodes = 0;
	for (i = 0; i < ann->n && st_n_nodes < ST_MAX_NODES; i++)
		if (ann->v[i]->n_child) {               /* operator nodes only */
			st_node[st_n_nodes] = ann->v[i];
			st_node_idx[st_n_nodes] = i;
			st_node_t[st_n_nodes] = 0;
			st_node_calls[st_n_nodes] = 0;
			st_n_nodes++;
		}
	for (i = 0; i < KAD_MAX_OP; i++) {
		st_orig_op[i] = kad_op_list[i];
		if (kad_op_list[i]) kad_op_list[i] = st_op_wrapper;
	}
	/* cost of the two timer reads the wrapper adds around each node */
	a = ST_NOW(); b = ST_NOW();
	st_timer_cost = b - a;
	st_installed = 1;
}

static void st_layers_uninstall(void)
{
	int i;
	if (!st_installed) return;
	for (i = 0; i < KAD_MAX_OP; i++) kad_op_list[i] = st_orig_op[i];
	st_installed = 0;
}

/* Multiply-accumulates done by one forward pass of node p (batch 1). */
static unsigned long long st_node_macs(const kad_node_t *p)
{
	const char *op = kad_op_name[p->op];
	unsigned long long out = (unsigned long long)kad_len(p);
	if (op == 0) return 0;
	if (!strcmp(op, "cmul") && p->n_child == 2) {
		/* cmul flattens its input to [rows, cols]: cols = len / d[0] */
		const kad_node_t *a = p->child[0];
		return out * (unsigned long long)(kad_len(a) / a->d[0]);
	}
	if (!strcmp(op, "matmul") && p->n_child == 2) {
		const kad_node_t *a = p->child[0];
		return out * (unsigned long long)a->d[a->n_d - 1];
	}
	if (!strcmp(op, "conv2d") && p->n_child == 2) {
		const kad_node_t *w = p->child[1];                 /* [C_out, C_in, kh, kw] */
		return out * (unsigned long long)w->d[1] * w->d[2] * w->d[3];
	}
	return 0;
}

static void st_report_layers(unsigned long long apply_total, int n_img)
{
	int k, j;
	unsigned long long sum = 0, macs_total = 0;
	if (!ST_PROFILE_LAYERS) return;
	printf("\n[LAYER] Inside kann_apply1: forward pass of each graph node, summed over %d images\n", n_img);
	printf("[LAYER] %-4s %-8s %-14s %8s %15s %13s %7s %11s %9s\n",
	       "node", "op", "output shape", "calls", "total", "per image", "share", "MACs/img", "cyc/MAC");
	for (k = 0; k < st_n_nodes; k++) {
		const kad_node_t *p = st_node[k];
		char shape[32];
		int pos = 0;
		unsigned long long macs, per;
		if (st_node_calls[k] == 0) continue;           /* not on the inference path */
		shape[0] = 0;
		for (j = 0; j < p->n_d && pos < 28; j++)
			pos += snprintf(shape + pos, sizeof(shape) - pos, j ? "x%d" : "%d", (int)p->d[j]);
		macs = st_node_macs(p);
		per = n_img ? st_node_t[k] / (unsigned long long)n_img : 0ULL;
		sum += st_node_t[k];
		macs_total += macs;
		printf("[LAYER] %-4d %-8s %-14s %8lu %15llu %13llu " ST_PCT_FMT,
		       st_node_idx[k], kad_op_name[p->op] ? kad_op_name[p->op] : "?", shape,
		       st_node_calls[k], st_node_t[k], per, ST_PCT_ARG(st_node_t[k], apply_total));
		if (macs) printf(" %11llu %5llu.%01llu\n", macs, per / macs, (per * 10ULL / macs) % 10ULL);
		else      printf(" %11s %9s\n", "-", "-");
	}
	printf("[LAYER] %-37s %15llu %13llu " ST_PCT_FMT " %11llu\n", "sum of nodes", sum,
	       n_img ? sum / (unsigned long long)n_img : 0ULL, ST_PCT_ARG(sum, apply_total), macs_total);
	if (apply_total > sum) {
		unsigned long long r = apply_total - sum;
		printf("[LAYER] %-37s %15llu %13llu " ST_PCT_FMT "\n", "KANN bookkeeping + wrapper", r,
		       n_img ? r / (unsigned long long)n_img : 0ULL, ST_PCT_ARG(r, apply_total));
	}
	printf("[LAYER] (each node time includes about %llu %s of timer-read cost; set ST_PROFILE_LAYERS 0 for an uninstrumented kann_apply1 number)\n",
	       st_timer_cost, ST_UNIT);
}

/* ------------------------------------------------------------------ */
/* 3b. Node times regrouped to match the inference-flow diagrams.      */
/*                                                                      */
/* One rule for both networks (the MLP diagram's rule): bias and ReLU   */
/* belong to their conv/dense layer; dropout, output dense, sigmoid     */
/* and argmax are each their own stage. That gives                      */
/*   MLP  6 stages: input, hidden dense+ReLU, dropout, output dense,    */
/*                  sigmoid, argmax                                     */
/*   CNN 10 stages: input, conv1+ReLU, conv2+ReLU, max pool, dropout,   */
/*                  dense+ReLU, dropout, output dense, sigmoid, argmax  */
/* The CNN's extra 4 are conv1, conv2, pooling and a second dropout;    */
/* the other 6 are the same stages as the MLP, so [COMMON] uses those   */
/* 6 plus one "conv feature extraction" row (0 for the MLP).            */
/* Argmax runs outside kann_apply1, so its time comes from the loop.    */
/* ------------------------------------------------------------------ */
enum { ST_C_INPUT = 0, ST_C_CONV, ST_C_HIDDEN, ST_C_DROP, ST_C_OUT, ST_C_SIGM, ST_C_ARGMAX, ST_C_N };
static const char *st_common_name[ST_C_N] = {
	"Input image (bind + KANN overhead)", "Conv feature extraction (CNN only)",
	"Hidden dense + ReLU", "Dropout bypass", "Output dense", "Sigmoid", "Argmax -> predicted digit (+ label check)"
};

static void st_print_stage_row(const char *tag, int num, const char *name, unsigned long long t,
                               unsigned long long macs, unsigned long long whole, int n_img)
{
	unsigned long long per = n_img ? t / (unsigned long long)n_img : 0ULL;
	if (num > 0) printf("%s %2d  %-44s", tag, num, name);
	else         printf("%s     %-44s", tag, name);
	printf(" %13llu " ST_PCT_FMT, per, ST_PCT_ARG(t, whole));
	if (macs) printf(" %11llu %5llu.%01llu\n", macs, per / macs, (per * 10ULL / macs) % 10ULL);
	else      printf(" %11s %9s\n", "-", "-");
}

static void st_report_stages(unsigned long long apply_total, unsigned long long argmax_total, int n_img)
{
	int k, n_conv = 0, n_dense = 0, dense_seen = 0, n_stage = 0, open = 0, g_common = 0;
	unsigned long long sum = 0, g_t = 0, g_macs = 0, whole = apply_total + argmax_total;
	unsigned long long c_t[ST_C_N], c_m[ST_C_N];
	const char *g_op = 0;
	char g_name[64];
	if (!ST_PROFILE_LAYERS) return;
	for (k = 0; k < ST_C_N; k++) c_t[k] = c_m[k] = 0;
	for (k = 0; k < st_n_nodes; k++)
		if (st_node_calls[k]) {
			sum += st_node_t[k];
			if (!strcmp(kad_op_name[st_node[k]->op], "cmul")) n_dense++;
		}
	c_t[ST_C_INPUT]  = apply_total > sum ? apply_total - sum : 0;
	c_t[ST_C_ARGMAX] = argmax_total;

	printf("\n[NET] Inference-flow stages (as in the flow diagram), per image\n");
	printf("[NET] %2s  %-44s %13s %7s %11s %9s\n", "#", "stage", "cycles/img", "share", "MACs/img", "cyc/MAC");
	st_print_stage_row("[NET]", ++n_stage, "Input image (bind + KANN overhead)", c_t[ST_C_INPUT], 0, whole, n_img);
	g_name[0] = 0;
	for (k = 0; k <= st_n_nodes; k++) {
		const kad_node_t *p = k < st_n_nodes ? st_node[k] : 0;
		const char *op;
		if (p && st_node_calls[k] == 0) continue;
		op = p ? kad_op_name[p->op] : 0;
		/* bias add and ReLU fold into the conv/dense stage just before them */
		if (p && open && g_op && (!strcmp(g_op, "conv2d") || !strcmp(g_op, "cmul")) &&
		    (!strcmp(op, "add") || !strcmp(op, "relu"))) {
			if (!strcmp(op, "relu")) {
				size_t L = strlen(g_name);
				snprintf(g_name + L, sizeof(g_name) - L, " + ReLU");
			}
			g_t += st_node_t[k];
			continue;
		}
		if (open) {
			st_print_stage_row("[NET]", ++n_stage, g_name, g_t, g_macs, whole, n_img);
			c_t[g_common] += g_t; c_m[g_common] += g_macs;
		}
		if (!p) break;
		open = 1; g_op = op; g_t = st_node_t[k]; g_macs = st_node_macs(p);
		if (!strcmp(op, "conv2d")) {
			const kad_node_t *w = p->child[1];
			snprintf(g_name, sizeof(g_name), "Convolution %d (%dx%d, %d->%d ch)", ++n_conv,
			         (int)w->d[2], (int)w->d[3], (int)w->d[1], (int)w->d[0]);
			g_common = ST_C_CONV;
		} else if (!strcmp(op, "max2d")) {
			snprintf(g_name, sizeof(g_name), "Max pooling (-> %dx%dx%d)",
			         (int)p->d[1], (int)p->d[2], (int)p->d[3]);
			g_common = ST_C_CONV;
		} else if (!strcmp(op, "cmul")) {
			const kad_node_t *a = p->child[0];
			int last = (++dense_seen == n_dense);
			snprintf(g_name, sizeof(g_name), "%s (%d->%d)", last ? "Output dense" : "Hidden dense",
			         (int)(kad_len(a) / a->d[0]), (int)p->d[p->n_d - 1]);
			g_common = last ? ST_C_OUT : ST_C_HIDDEN;
		} else if (!strcmp(op, "select") || !strcmp(op, "dropout")) {
			snprintf(g_name, sizeof(g_name), "Dropout bypass");
			g_common = ST_C_DROP;
		} else if (!strcmp(op, "sigm")) {
			snprintf(g_name, sizeof(g_name), "Sigmoid (10 scores)");
			g_common = ST_C_SIGM;
		} else {
			snprintf(g_name, sizeof(g_name), "%s", op);
			g_common = ST_C_CONV;   /* any other op would be a feature-extraction op */
		}
	}
	st_print_stage_row("[NET]", ++n_stage, "Argmax -> predicted digit (+ label check)", argmax_total, 0, whole, n_img);
	st_print_stage_row("[NET]", 0, "TOTAL (kann_apply1 + argmax)", whole, 0, whole, n_img);

	printf("\n[COMMON] Common stages, same rows for MLP and CNN, per image\n");
	printf("[COMMON]     %-44s %13s %7s %11s %9s\n", "stage", "cycles/img", "share", "MACs/img", "cyc/MAC");
	for (k = 0; k < ST_C_N; k++)
		st_print_stage_row("[COMMON]", 0, st_common_name[k], c_t[k], c_m[k], whole, n_img);
	st_print_stage_row("[COMMON]", 0, "TOTAL", whole, 0, whole, n_img);
}

#endif


