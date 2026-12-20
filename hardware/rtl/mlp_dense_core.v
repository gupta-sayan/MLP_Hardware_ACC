`timescale 1 ns / 1 ps
//
// mlp_dense_core.v -- dense-layer engine for the MNIST MLP accelerator.
//
// One run computes n_out outputs of   y[j] = sat(round_shift(relu?(sum_i w[j][i]*x[i] + b?[j]), shift))
// bit-exactly as dense_run() in accel/model/mlp_qmodel.h.
//
// Organisation
//   * P MAC lanes. Lane l computes neurons j = g*P + l for groups g = 0,1,...
//   * Weights live in P banks (one per lane). Neuron j's row is in bank (j % P)
//     at word address  w_base + (j / P) * n_in + i.
//   * Two input buffers: X (image, written over AXI) and H (hidden activations,
//     written by the core itself). src_h selects which one a run reads.
//   * Results go to the H buffer (dst_h = 1, saturated to 16 bits) or to the
//     result RAM (dst_h = 0, saturated to 32 bits) that the CPU reads.
//
// Pipeline per group (one input per cycle once full):
//   issue address -> RAM read (registered) -> multiply (registered) -> accumulate
// then 3 cycles per lane to add bias, apply ReLU, round, shift and saturate.
//
// Cycles per run = ceil(n_out/P) * (n_in + 4 + 4*P)   (784x64, P=8: 6560 cycles).
//
module mlp_dense_core #(
    parameter integer P         = 8,     // MAC lanes
    parameter integer WADDR_W   = 13,    // weight words per bank = 2^WADDR_W
    parameter integer XADDR_W   = 10,    // input buffer depth (>= 784)
    parameter integer HADDR_W   = 6,     // hidden buffer / result RAM depth (>= 64)
    parameter integer BADDR_W   = 7      // bias RAM depth
) (
    input  wire                 clk,
    input  wire                 rstn,

    // run configuration (held stable while busy)
    input  wire                 start,       // one-cycle pulse
    input  wire [10:0]          cfg_n_in,
    input  wire [7:0]           cfg_n_out,
    input  wire [WADDR_W-1:0]   cfg_w_base,
    input  wire [BADDR_W-1:0]   cfg_b_base,
    input  wire [5:0]           cfg_shift,
    input  wire                 cfg_relu,
    input  wire                 cfg_bias,
    input  wire                 cfg_src_h,
    input  wire                 cfg_dst_h,
    output reg                  busy,
    output reg                  done,        // one-cycle pulse at the end of a run
    output reg  [31:0]          cycles,      // length of the last run

    // CPU write ports (from the AXI wrapper)
    input  wire                 w_we,
    input  wire [7:0]           w_lane,
    input  wire [WADDR_W-1:0]   w_addr,
    input  wire [15:0]          w_data,
    input  wire                 x_we,
    input  wire [XADDR_W-1:0]   x_addr,
    input  wire [15:0]          x_data,
    input  wire                 b_we,
    input  wire [BADDR_W-1:0]   b_addr,
    input  wire [31:0]          b_data,

    // CPU read port for results (registered, one cycle latency)
    input  wire [HADDR_W-1:0]   r_addr,
    output reg  [31:0]          r_data
);

    // ------------------------------------------------------------------
    // memories
    // ------------------------------------------------------------------
    reg [15:0] xbuf [0:(1<<XADDR_W)-1];
    reg [15:0] hbuf [0:(1<<HADDR_W)-1];
    reg [31:0] bmem [0:(1<<BADDR_W)-1];
    reg [31:0] rmem [0:(1<<HADDR_W)-1];

    reg  [XADDR_W-1:0]  rd_i;          // input index being issued
    reg  [WADDR_W-1:0]  rd_w;          // weight address being issued
    reg  [15:0]         x_q, h_q;      // registered buffer outputs
    reg  [BADDR_W-1:0]  b_raddr;
    reg  [31:0]         b_q;

    reg  [HADDR_W-1:0]  wr_j;          // result write address
    reg  [31:0]         wr_val;
    reg                 wr_r, wr_h;    // write strobes

    always @(posedge clk) begin
        if (x_we) xbuf[x_addr] <= x_data;
        x_q <= xbuf[rd_i];
    end
    always @(posedge clk) begin
        if (wr_h) hbuf[wr_j] <= wr_val[15:0];
        h_q <= hbuf[rd_i[HADDR_W-1:0]];
    end
    always @(posedge clk) begin
        if (b_we) bmem[b_addr] <= b_data;
        b_q <= bmem[b_raddr];
    end
    always @(posedge clk) begin
        if (wr_r) rmem[wr_j] <= wr_val;
        r_data <= rmem[r_addr];
    end

    // weight banks, one per lane
    wire [15:0] w_q [0:P-1];
    genvar gl;
    generate
        for (gl = 0; gl < P; gl = gl + 1) begin : bank
            reg [15:0] wmem [0:(1<<WADDR_W)-1];
            reg [15:0] q;
            always @(posedge clk) begin
                if (w_we && w_lane == gl) wmem[w_addr] <= w_data;
                q <= wmem[rd_w];
            end
            assign w_q[gl] = q;
        end
    endgenerate

    // ------------------------------------------------------------------
    // datapath: multiply and accumulate, one lane each
    // ------------------------------------------------------------------
    reg                 s1_v, s2_v;    // valid at RAM outputs / at products
    reg                 acc_clr;
    wire signed [15:0]  xin = cfg_src_h ? h_q : x_q;
    reg  signed [31:0]  prod [0:P-1];
    reg  signed [47:0]  acc  [0:P-1];
    integer l;

    always @(posedge clk) begin
        for (l = 0; l < P; l = l + 1) begin
            prod[l] <= $signed(w_q[l]) * xin;
            if (acc_clr)
                acc[l] <= 48'sd0;
            else if (s2_v)
                acc[l] <= acc[l] + {{16{prod[l][31]}}, prod[l]};
        end
    end

    // ------------------------------------------------------------------
    // control
    // ------------------------------------------------------------------
    localparam S_IDLE = 3'd0, S_GRP = 3'd1, S_STREAM = 3'd2, S_DRAIN = 3'd3,
               S_FA = 3'd4, S_FB = 3'd5, S_FC = 3'd6, S_FD = 3'd7;

    reg  [2:0]          state;
    reg  [7:0]          grp_j0;        // first neuron of the current group
    reg  [WADDR_W-1:0]  grp_base;      // w_base + g * n_in
    reg  [7:0]          fl;            // lane being finalised
    reg  [1:0]          drain;
    reg                 issuing;

    // finalisation stages
    reg  signed [47:0]  f_acc;
    reg  signed [47:0]  f_rnd;         // after bias, ReLU and rounding offset
    wire signed [47:0]  f_bias  = {{16{b_q[31]}}, b_q};
    wire signed [47:0]  f_sum   = f_acc + (cfg_bias ? f_bias : 48'sd0);
    wire signed [47:0]  f_relu  = (cfg_relu && f_sum[47]) ? 48'sd0 : f_sum;
    wire signed [47:0]  f_half  = (cfg_shift == 6'd0) ? 48'sd0 : (48'sd1 <<< (cfg_shift - 6'd1));
    wire signed [47:0]  f_shift = f_rnd >>> cfg_shift;
    wire        [7:0]   f_j     = grp_j0 + fl;
    // saturation
    wire sat16_hi = (f_shift > 48'sd32767);
    wire sat16_lo = (f_shift < -48'sd32768);
    wire sat32_hi = (f_shift > 48'sd2147483647);
    wire sat32_lo = (f_shift < -48'sd2147483648);
    wire [31:0] f_out16 = sat16_hi ? 32'h00007fff : sat16_lo ? 32'hffff8000 : {{16{f_shift[15]}}, f_shift[15:0]};
    wire [31:0] f_out32 = sat32_hi ? 32'h7fffffff : sat32_lo ? 32'h80000000 : f_shift[31:0];

    always @(posedge clk) begin
        if (!rstn) begin
            state <= S_IDLE; busy <= 1'b0; done <= 1'b0; cycles <= 32'd0;
            s1_v <= 1'b0; s2_v <= 1'b0; acc_clr <= 1'b0; issuing <= 1'b0;
            wr_r <= 1'b0; wr_h <= 1'b0; rd_i <= 0; rd_w <= 0; b_raddr <= 0;
            grp_j0 <= 8'd0; grp_base <= 0; fl <= 8'd0; drain <= 2'd0;
            f_acc <= 48'sd0; f_rnd <= 48'sd0; wr_j <= 0; wr_val <= 32'd0;
        end else begin
            done    <= 1'b0;
            wr_r    <= 1'b0;
            wr_h    <= 1'b0;
            acc_clr <= 1'b0;
            s1_v    <= issuing;
            s2_v    <= s1_v;
            if (busy) cycles <= cycles + 32'd1;

            case (state)
            S_IDLE: if (start) begin
                busy <= 1'b1; cycles <= 32'd0;
                grp_j0 <= 8'd0; grp_base <= cfg_w_base;
                state <= S_GRP;
            end

            S_GRP: begin                       // clear accumulators, start streaming
                acc_clr <= 1'b1;
                rd_i    <= 0;
                rd_w    <= grp_base;
                issuing <= 1'b1;
                state   <= S_STREAM;
            end

            S_STREAM: begin                    // one input index per cycle
                if (rd_i == cfg_n_in - 11'd1) begin
                    issuing <= 1'b0;
                    drain   <= 2'd2;
                    state   <= S_DRAIN;
                end else begin
                    rd_i <= rd_i + 1'b1;
                    rd_w <= rd_w + 1'b1;
                end
            end

            S_DRAIN: begin                     // let the last product reach the accumulator
                if (drain == 2'd0 && !s1_v && !s2_v) begin
                    fl <= 8'd0;
                    state <= S_FA;
                end else if (drain != 2'd0)
                    drain <= drain - 2'd1;
            end

            S_FA: begin                        // read bias, select lane accumulator
                b_raddr <= cfg_b_base + f_j[BADDR_W-1:0];
                f_acc   <= acc[fl];
                state   <= S_FB;
            end

            S_FB: begin                        // wait for bias RAM
                state <= S_FC;
            end

            S_FC: begin                        // bias + ReLU + rounding offset
                f_rnd <= f_relu + f_half;
                state <= S_FD;
            end

            S_FD: begin                        // shift, saturate, write, next lane/group
                if (f_j < cfg_n_out) begin
                    wr_j   <= f_j[HADDR_W-1:0];
                    wr_val <= cfg_dst_h ? f_out16 : f_out32;
                    wr_h   <= cfg_dst_h;
                    wr_r   <= ~cfg_dst_h;
                end
                if (fl != P - 1 && f_j + 8'd1 < cfg_n_out) begin
                    fl    <= fl + 8'd1;
                    state <= S_FA;
                end else if (grp_j0 + P < cfg_n_out) begin
                    grp_j0   <= grp_j0 + P;
                    grp_base <= grp_base + {{(WADDR_W-11){1'b0}}, cfg_n_in};
                    state    <= S_GRP;
                end else begin
                    busy  <= 1'b0;
                    done  <= 1'b1;
                    state <= S_IDLE;
                end
            end
            endcase
        end
    end

endmodule
