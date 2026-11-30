#include <unistd.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>  /* ECE695R: strlen(), used on the row names */
#include "kann/kann_data.h"
#include "kann/kann.h"
#ifndef ECE695R        /* build for the host with -DECE695R=0 */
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

/* ECE695R project: per-stage timestamps (program stages, loop parts,
   and each layer inside kann_apply1). Set to 0 for the plain
   "kann_apply1 only" number used in the baseline table. */
#define ST_PROFILE_LAYERS 1
#include "stage_timing.h"

int main(int argc, char *argv[])
{
	kann_t *ann;
	kann_data_t *x, *y;
	char *fn_in = 0, *fn_out = 0;
	int c, mini_size = 64, max_epoch = 20, max_drop_streak = 10, seed = 131, n_h_fc = 128, n_h_flt = 32, n_threads = 1;
	float lr = 0.001f, dropout = 0.2f, frac_val = 0.1f;

#if ECE695R
	/* The MicroBlaze comes out of reset with its caches off, and everything
	   here runs from DDR. Without this inference is several times slower. */
	Xil_ICacheEnable();
	Xil_DCacheEnable();

	unsigned long long t_begin, t_end;

	/* Timer first, so every stage after this point gets a timestamp. */
	if (ece695r_timer_start() != XST_SUCCESS) {
		printf("[ERROR] Cannot start the AXI timer\n");
		return 1;
	}
	st_mark("timer started");
	video_clear();
	st_mark("video_clear (framebuffer)");
#else
	while ((c = getopt(argc, argv, "i:o:m:h:f:d:s:t:v:")) >= 0) {
		if (c == 'i') fn_in = optarg;
		else if (c == 'o') fn_out = optarg;
		else if (c == 'm') max_epoch = atoi(optarg);
		else if (c == 'h') n_h_fc = atoi(optarg);
		else if (c == 'f') n_h_flt = atoi(optarg);
		else if (c == 'd') dropout = atof(optarg);
		else if (c == 's') seed = atoi(optarg);
		else if (c == 't') n_threads = atoi(optarg);
		else if (c == 'v') frac_val = atof(optarg);
	}

	if (argc - optind == 0 || (argc - optind == 1 && fn_in == 0)) {
		FILE *fp = stdout;
		fprintf(fp, "Usage: mnist-cnn [-i model] [-o model] [-t nThreads] <x.knd> [y.knd]\n");
		return 1;
	}
#endif

	kad_trap_fe();
	kann_srand(seed);
#if ECE695R
	/* There is no filesystem on the board. lscript.ld links the model
	   file into the executable, and fmemopen hands those bytes to KANN's
	   own loader as if they had been read from disk. */
	printf("[INFO] Loading the embedded model...\n");
	FILE *mp = fmemopen((void *)kan_file, kan_file_size, "rb");
	ann = kann_load_fp(mp);
	fclose(mp);
	st_mark("model loaded (kann_load_fp)");
#else
	if (fn_in) {
		printf("[INFO] Loading model from %s...\n", fn_in);
		ann = kann_load(fn_in);
	} else {
		kad_node_t *t;
		t = kad_feed(4, 1, 1, 28, 28), t->ext_flag |= KANN_F_IN;
		t = kad_relu(kann_layer_conv2d(t, n_h_flt, 3, 3, 1, 1, 0, 0)); // 3x3 kernel; 1x1 stride; 0x0 padding
		t = kad_relu(kann_layer_conv2d(t, n_h_flt, 3, 3, 1, 1, 0, 0));
		t = kad_max2d(t, 2, 2, 2, 2, 0, 0); // 2x2 kernel; 2x2 stride; 0x0 padding
		t = kann_layer_dropout(t, dropout);
		t = kann_layer_dense(t, n_h_fc);
		t = kad_relu(t);
		t = kann_layer_dropout(t, dropout);
		ann = kann_new(kann_layer_cost(t, 10, KANN_C_CEB), 0);
	}
#endif

#if ECE695R
	printf("[INFO] Loading the embedded test images...\n");
	FILE *dp = fmemopen((void *)knd_file, knd_file_size, "r");
	x = kann_data_read_fp(dp);
	fclose(dp);
	st_mark("test images parsed (.knd)");
	assert(x->n_col == 28 * 28);
	y = 0; // force-run inference

#if USE_HDMI_DISPLAY
	int image_row, image_col;
	int images_per_row = VIDEO_COLS;
	int images_per_col = VIDEO_ROWS;
	for (image_col = 0; image_col < images_per_col; image_col++) {
		for (image_row = 0; image_row < images_per_row; image_row++) {
			int image_index = (image_col * images_per_row) + image_row;
			if (image_index >= x->n_row) break;
			video_draw_digit(image_row, image_col, x->x[image_index]);
			/* The true label, where the character buffer used to put it. */
			video_draw_label(image_row, image_col, 0, 'L',
					x->rname[image_index][strlen(x->rname[image_index])-1] - '0',
					255, 255, 255);
		}
	}
	/* Start scanning out now, so predictions appear as they are made. The
	   reader re-reads this buffer from DDR continuously once started, which
	   measures at about 0.2% on inference -- worth it for a live display. */
	st_mark("digits + true labels drawn");
	video_show();
	st_mark("video_show (HDMI scanout on)");
#endif

#else
	x = kann_data_read(argv[optind]); // kann_data_t x;
	assert(x->n_col == 28 * 28);
	y = argc - optind >= 2? kann_data_read(argv[optind+1]) : 0;
#endif

	if (y) { // training
		assert(y->n_col == 10);
		if (n_threads > 1) kann_mt(ann, n_threads, mini_size);
		kann_train_fnn1(ann, lr, mini_size, max_epoch, max_drop_streak, frac_val, x->n_row, x->x, y->x);
		if (fn_out) kann_save(fn_out, ann);
		kann_data_free(y);
	} else { // inference
		int i, j, n_out;
		int num_correct_classifications = 0;
		/* stage-timing scratch: timestamps inside the loop */
		unsigned long long t_a = 0, t_b = 0, t_c = 0, t_d = 0;
		(void)t_d;
		kann_switch(ann, 0);
		n_out = kann_dim_out(ann); // n_out: num_classes (0-9)
		assert(n_out == 10);

#if ECE695R
		int number_of_images_to_process = (NUM_TEST_IMAGES < x->n_row)? NUM_TEST_IMAGES : x->n_row;
#if USE_HDMI_DISPLAY
		int number_of_images_on_screen = images_per_row * images_per_col;
		number_of_images_to_process = (number_of_images_to_process < number_of_images_on_screen)? number_of_images_to_process : number_of_images_on_screen;
#endif
		printf("[INFO] Starting classification of %d test images...\n", number_of_images_to_process);

		st_mark("inference setup (kann_switch, printf)");
		st_layers_install(ann);   /* time each graph node from here on */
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
				y = kann_apply1(ann, x->x[image_index]); // x->x[i]: each image as an array of float
				t_b = ST_NOW();
				st_loop[ST_LOOP_APPLY] += t_b - t_a;
				st_apply_sample(image_index, t_b - t_a);
				int golden = x->rname[image_index][strlen(x->rname[image_index])-1] - '0'; // golden label parsed from x->rname[i]
				int inferred = 0; // class which has the max score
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
				printf("[INFO] Image[%d] classified as %d (should be %d)\n", image_index, inferred, golden);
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
			y = kann_apply1(ann, x->x[i]); // x->x[i]: each image as an array of float
			t_b = ST_NOW();
			st_loop[ST_LOOP_APPLY] += t_b - t_a;
			st_apply_sample(i, t_b - t_a);
			int golden = x->rname[i][strlen(x->rname[i])-1] - '0'; // golden label parsed from x->rname[i]
			int inferred = 0; // class which has the max score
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
			printf("[INFO] Image[%d] classified as %d (should be %d)\n", i, inferred, golden);
			st_loop[ST_LOOP_PRINTF] += ST_NOW() - t_c;
		}
#endif

#else
		for (i = 0; i < x->n_row; ++i) {
			const float *y;
			y = kann_apply1(ann, x->x[i]);
			if (x->rname) printf("%s\t", x->rname[i]);
			for (j = 0; j < n_out; ++j) {
				if (j) putchar('\t');
				printf("%.3g", y[j] + 1.0f - 1.0f);
			}
			putchar('\n');
		}
#endif
#if ECE695R
		t_end = ece695r_timer_read();
#endif
		st_mark("classification loop");
		st_layers_uninstall();   /* back to the original KANN operators */
#if ECE695R
		/* ECE695R: only the board path counts correct classifications; the
		   host path above prints each output vector instead, as upstream did. */
		printf("[RESULT] %d out of %d images (%0.2f%%) classified correctly\n", num_correct_classifications, number_of_images_to_process, (float) num_correct_classifications / (float) number_of_images_to_process * 100.0f);
#endif

		st_mark("accuracy printed");

#if ECE695R
		/* Same two lines as the baseline table, so old and new runs compare. */
		ece695r_timer_report("inference (whole loop)", t_end - t_begin);
		ece695r_timer_report("kann_apply1 only", st_loop[ST_LOOP_APPLY]);
		printf("[INFO] images timed: %d\n", number_of_images_to_process);
		/* New: where the loop time goes, and where kann_apply1's time goes. */
		st_report_loop(t_end - t_begin, number_of_images_to_process);
		st_report_layers(st_loop[ST_LOOP_APPLY], number_of_images_to_process);
		st_report_stages(st_loop[ST_LOOP_APPLY], st_loop[ST_LOOP_ARGMAX], number_of_images_to_process);
#endif
		st_mark("timing reports printed");
	}

	kann_data_free(x);
	kann_delete(ann);
	st_mark("cleanup (kann_delete, data_free)");
	st_report_marks();   /* the per-stage timestamp table */
#if ECE695R
	/* The display keeps scanning DDR after main() returns, so the last
	   predictions stay on screen. Disabling the write-back D-cache flushes
	   it first (microblaze_disable_dcache calls microblaze_flush_dcache),
	   which both pushes out anything still dirty and stops stale lines
	   landing on the next program the debugger downloads. */
	Xil_DCacheDisable();
	Xil_ICacheDisable();
#endif
	return 0;
}