# MLP inference accelerator on a MicroBlaze SoC

ECE 695 SoC Design, Purdue University, Fall 2026, final project (standard option).
Rishika Parihar and Sayan Gupta.

An 8-lane int16 multiply-accumulate accelerator, written in Verilog, runs both dense layers of the
KANN MNIST MLP (784 → 64 ReLU → 10) on the RealDigital Urbana board (Spartan-7 XC7S50, MicroBlaze at
100 MHz). Together with five measured whole-program changes, the demo program runs **7.09x faster**
than the -O2 software baseline, with 100/100 test images correct at every step.

| | -O2 software | Final | Speedup |
| --- | --- | --- | --- |
| Inference, cycles per image | 1,533,429 | 49,175 | 31.2x |
| Whole program, 100 images | 2,934.7 ms | 413.7 ms | 7.09x |

Final system: 20,016 LUT (61.4%), 23,244 FF (35.6%), 60 BRAM tiles (80%), 15 DSP (12.5%),
timing met at 100 MHz (WNS +0.204 ns), 1.349 W estimated. The accelerator itself is 1,105 LUT,
1,137 FF, 34 BRAM tiles and 8 DSP.

## Repository layout

```
hardware/
  rtl/                 accelerator RTL (final design, V2)
    mlp_accel_axi.v      AXI4-Lite slave: register map, weight/input/bias write ports, result readout
    mlp_dense_core.v     dense-layer engine: 8 MAC lanes, 8 weight banks, result stage
  reference/           axi_reg_array.v, the course AXI4-Lite template the wrapper is based on
  vivado/
    baseline/          original course system (.xsa and block design), used for the -O2 baseline
    final/             final system: block design Tcl, .xsa with bitstream, .bit, board constraints (Urbana.xdc)
verification/
  model/               bit-exact C model of the int16 arithmetic and the vector generators
  golden/              test vectors from the trained model (weights, inputs, expected outputs)
  Makefile             make check: regenerates golden/ and confirms it is identical
software/
  stages/              the host program for each measured stage (see the table below)
  common/              KANN library, course support code, trained model, 100 test images
  vitis_app/           UserConfig.cmake (-O2) and linker script for the Vitis application
logs/
  baseline/            -O0 and -O2 board runs, CNN -O2 profile, number-format study, starter files
  accelerator/         accelerator measurement runs (V0/V1 partial logs, V2 cost breakdown, 32-lane sweep)
  stages/              board runs of Stages 2 to 6
  vivado/              utilisation, timing and power reports (V2, V2 + UART 16550, final; *_final.txt = the build in hardware/vivado/final)
```

## Stages

Every stage is cumulative and measured against the same -O2 baseline (100 images per run).

| # | Change | Hardware | Program | Log | Whole program | vs -O2 |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | -O2 software baseline | original system | `stage0_baseline.c` | `logs/baseline/mlp_O2.log` | 2,934.7 ms | 1.00x |
| 1 | V2 accelerator | + accelerator | `stage2_fastparse.c` with `FAST_PARSE 0` | `logs/accelerator/V1_modeF_partial.log` | 1,554.3 ms | 1.89x |
| 2 | Fast parser | same | `stage2_fastparse.c` | `logs/stages/P1_v2.log` | 1,113.6 ms | 2.64x |
| 3 | AXI UART 16550 at 1,562,500 baud | + UART 16550 | `stage4_intweights.c`, weights converted with `acc_q` (note 1) | `logs/stages/P2_v2.log` | 522.9 ms | 5.61x |
| 4 | Integer weight conversion | same | `stage4_intweights.c` | `logs/stages/P3_v2.log` | 466.1 ms | 6.30x |
| 5 | Interrupt-driven UART output | + AXI interrupt controller | `stage5_uart_irq.c` | `logs/stages/P4_v2irq.log` | 433.7 ms | 6.77x |
| 6 | One-pass test-image loader | same (final system) | `stage6_onepass.c` | `logs/stages/P5_v2.log` | **413.7 ms** | **7.09x** |

Note 1: in `acc_load_layer()`, replace `acc_q16i(row[i], fw)` with `acc_q(row[i], ldexpf(1.0f, fw), 16)`.

Build switches at the top of the stage programs:

| Switch | Values |
| --- | --- |
| `ACCEL_MODE` | 0 software only; 1 hidden layer in hardware, rest in KANN; 2 both layers in hardware, CPU takes the argmax (used for Stages 1-6) |
| `FAST_PARSE` | 0 KANN's parser; 1 cached-token loader (Stage 2); 2 one-pass loader (Stage 6) |
| `UART_16550` | 1 console on the AXI UART 16550 at `UART_BAUD` (100 MHz / (16 x 4) = 1,562,500 baud); 0 UART Lite at 115,200 |
| `UART_TX_IRQ` | 1 interrupt-driven console output through the AXI interrupt controller (Stages 5-6); 0 polled printf. Needs `UART_16550 1` |
| `ACC_DIAG` | 1 adds one-time checks before the timed loop (`[EXACT]` model comparison, `[BREAK]` cost split, about 2 s); 0 for timing runs |

`logs/stages/P1_sw.log` is the Stage 2 parser in a software-only build (2,483.2 ms), which shows that
its gain does not depend on the accelerator.

## Accelerator in brief

- Memory-mapped at 0x4000 (ID register 0x4D4C5031), driven by register writes and reads over AXI4-Lite.
- 8 lanes; lane *l* computes neurons *j* = 8*g* + *l*. Each lane has its own BRAM bank of 8,192 int16
  weights and one DSP multiply-accumulate into a 48-bit sum. One input value per cycle once the pipeline is full.
- Layer 1 (784 → 64) takes 8 × 820 = 6,560 cycles (7.54 MACs per cycle, 94% of peak). Its outputs stay
  in the on-chip hidden buffer, which layer 2 (64 → 10, 176 cycles) reads. Only the 10 scores return to the CPU.
- Number format: input Q14, hidden weights Q15, hidden activations Q9, output weights Q13, output Q16;
  round half up, shift, saturate. Sigmoid is dropped (monotonic, so argmax is unchanged).

## Rebuilding and running

Tools: Vivado and Vitis 2023.2.

1. **Hardware:** use `hardware/vivado/final/system_final.xsa` (it contains the bitstream) or
   `system_final.bit` directly. To rebuild instead: create a project for the XC7S50, add
   `hardware/rtl/*.v` and `Urbana.xdc`, add the course IP repository (RealDigital `hdmi_tx`) to the
   IP paths, source `system_bd_final.tcl`, create the HDL wrapper and generate the bitstream.
   The accelerator is a module reference, so its RTL must be added before the Tcl script is sourced.

   The final build uses 20,016 LUT, 23,244 FF, 60 BRAM tiles and 15 DSP, with WNS +0.204 ns
   (`logs/vivado/util_final.txt`, `timing_final.txt`). This bitstream was rebuilt after comments were
   removed from the RTL. It differs from the bitstream measured on the board only in the 6-byte
   build timestamp of the file header; the configuration data is identical.
2. **Platform:** in Vitis, create a platform from `system_final.xsa` (standalone, MicroBlaze).
   For Stage 0 use `hardware/vivado/baseline/system_wrapper.xsa`.
3. **Application:** create an empty application on that platform. Copy into its `src/`:
   `software/common/*`, `software/vitis_app/UserConfig.cmake` and `lscript.ld`, and one program from
   `software/stages/` renamed to `mlp.c`. Build.
4. **Run:** start the serial log before programming the board, then run the application:

   ```bash
   tio -b 1562500 -L --log-file run.log /dev/ttyUSB1      # Stages 3-6 (UART 16550)
   tio -b 115200  -L --log-file run.log /dev/ttyUSB1      # Stages 0-2 (UART Lite)
   grep -a "RESULT\|kann_apply1 only\|STAGE\] TOTAL" run.log
   ```

   The program prints the accuracy, the inference cycles per image and a timestamp for every program stage.

## Verification

- `verification/model/mlp_qmodel.h` is the bit-exact specification of the accelerator's arithmetic.
- `cd verification && make check` rebuilds the test vectors from the trained model and confirms they
  match `golden/` byte for byte. The model itself scores 100/100, in agreement with float on every image.
- On the board, the measurement build compared all 1,000 output scores with the model (0 mismatches,
  `logs/accelerator/V2m_P8.log`, `[EXACT]` line). Every build in `logs/` classifies 100/100 images.
