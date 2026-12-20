`timescale 1 ns / 1 ps
//
// mlp_accel_axi.v -- AXI4-Lite wrapper for mlp_dense_core.
//
// The AXI4-Lite handshake below is the course template (axi_reg_array.v)
// unchanged; only the address width, the register decode and the read
// multiplexer are replaced. Values the hardware produces (STATUS, CYCLES,
// R_DATA, ID) are fed into the read multiplexer directly and are never
// stored in a CPU-written register, so a CPU write cannot overwrite them.
//
// Register map (byte offsets, 32-bit registers)
//   0x00 CTRL     W   bit0: start a run (self-clearing)
//   0x04 STATUS   R   bit0: busy, bit1: done (sticky, cleared by start)
//   0x08 CFG      RW  bit0 relu_en, bit1 bias_en, bit2 src_h, bit3 dst_h
//   0x0C N_IN     RW  inputs per neuron (1..1024)
//   0x10 N_OUT    RW  neurons in this run (1..64)
//   0x14 W_BASE   RW  first weight word of this layer in each bank
//   0x18 B_BASE   RW  first bias of this layer
//   0x1C SHIFT    RW  right shift applied after accumulation (0..47)
//   0x20 W_PTR    RW  [31:24] bank (lane), [15:0] word address
//   0x24 W_DATA   W   write one int16 weight at W_PTR, then W_PTR += 1
//   0x28 W_DATA2  W   write two int16 weights (low half first), W_PTR += 2
//   0x2C X_PTR    RW  input buffer address
//   0x30 X_DATA   W   write one int16 input, X_PTR += 1
//   0x34 X_DATA2  W   write two int16 inputs (low half first), X_PTR += 2
//   0x38 B_PTR    RW  bias address
//   0x3C B_DATA   W   write one int32 bias, B_PTR += 1
//   0x40 R_PTR    RW  result address
//   0x44 R_DATA   R   read one int32 result, R_PTR += 1 after each read
//   0x48 CYCLES   R   clock cycles of the last run
//   0x4C ID       R   0x4D4C5031 ("MLP1")
//   0x50 SCRATCH  RW  free register for bus tests
//   0x54 PARAMS   R   [7:0] lanes P, [15:8] log2 bank depth
//
module mlp_accel_axi #
(
    parameter integer P                  = 8,
    parameter integer WADDR_W            = 13,
    parameter integer C_S_AXI_DATA_WIDTH = 32,
    parameter integer C_S_AXI_ADDR_WIDTH = 7
)
(
    input  wire                                S_AXI_ACLK,
    input  wire                                S_AXI_ARESETN,
    input  wire [C_S_AXI_ADDR_WIDTH-1 : 0]     S_AXI_AWADDR,
    input  wire [2 : 0]                        S_AXI_AWPROT,
    input  wire                                S_AXI_AWVALID,
    output wire                                S_AXI_AWREADY,
    input  wire [C_S_AXI_DATA_WIDTH-1 : 0]     S_AXI_WDATA,
    input  wire [(C_S_AXI_DATA_WIDTH/8)-1 : 0] S_AXI_WSTRB,
    input  wire                                S_AXI_WVALID,
    output wire                                S_AXI_WREADY,
    output wire [1 : 0]                        S_AXI_BRESP,
    output wire                                S_AXI_BVALID,
    input  wire                                S_AXI_BREADY,
    input  wire [C_S_AXI_ADDR_WIDTH-1 : 0]     S_AXI_ARADDR,
    input  wire [2 : 0]                        S_AXI_ARPROT,
    input  wire                                S_AXI_ARVALID,
    output wire                                S_AXI_ARREADY,
    output wire [C_S_AXI_DATA_WIDTH-1 : 0]     S_AXI_RDATA,
    output wire [1 : 0]                        S_AXI_RRESP,
    output wire                                S_AXI_RVALID,
    input  wire                                S_AXI_RREADY
);

    // ------------------------------------------------------------------
    // AXI4-Lite handshake (from the course template, unchanged)
    // ------------------------------------------------------------------
    reg [C_S_AXI_ADDR_WIDTH-1 : 0] axi_awaddr;
    reg                            axi_awready;
    reg                            axi_wready;
    reg [1 : 0]                    axi_bresp;
    reg                            axi_bvalid;
    reg [C_S_AXI_ADDR_WIDTH-1 : 0] axi_araddr;
    reg                            axi_arready;
    reg [C_S_AXI_DATA_WIDTH-1 : 0] axi_rdata;
    reg [1 : 0]                    axi_rresp;
    reg                            axi_rvalid;

    localparam integer ADDR_LSB          = (C_S_AXI_DATA_WIDTH/32) + 1;
    localparam integer OPT_MEM_ADDR_BITS = C_S_AXI_ADDR_WIDTH - ADDR_LSB - 1;

    wire                           slv_reg_rden;
    wire                           slv_reg_wren;
    reg [C_S_AXI_DATA_WIDTH-1:0]   reg_data_out;
    reg                            aw_en;

    assign S_AXI_AWREADY = axi_awready;
    assign S_AXI_WREADY  = axi_wready;
    assign S_AXI_BRESP   = axi_bresp;
    assign S_AXI_BVALID  = axi_bvalid;
    assign S_AXI_ARREADY = axi_arready;
    assign S_AXI_RDATA   = axi_rdata;
    assign S_AXI_RRESP   = axi_rresp;
    assign S_AXI_RVALID  = axi_rvalid;

    always @( posedge S_AXI_ACLK ) begin
        if ( S_AXI_ARESETN == 1'b0 ) begin
            axi_awready <= 1'b0;
            aw_en <= 1'b1;
        end else begin
            if (~axi_awready && S_AXI_AWVALID && S_AXI_WVALID && aw_en) begin
                axi_awready <= 1'b1;
                aw_en <= 1'b0;
            end else if (S_AXI_BREADY && axi_bvalid) begin
                aw_en <= 1'b1;
                axi_awready <= 1'b0;
            end else begin
                axi_awready <= 1'b0;
            end
        end
    end

    always @( posedge S_AXI_ACLK ) begin
        if ( S_AXI_ARESETN == 1'b0 )
            axi_awaddr <= 0;
        else if (~axi_awready && S_AXI_AWVALID && S_AXI_WVALID && aw_en)
            axi_awaddr <= S_AXI_AWADDR;
    end

    always @( posedge S_AXI_ACLK ) begin
        if ( S_AXI_ARESETN == 1'b0 )
            axi_wready <= 1'b0;
        else if (~axi_wready && S_AXI_WVALID && S_AXI_AWVALID && aw_en)
            axi_wready <= 1'b1;
        else
            axi_wready <= 1'b0;
    end

    assign slv_reg_wren = axi_wready && S_AXI_WVALID && axi_awready && S_AXI_AWVALID;

    always @( posedge S_AXI_ACLK ) begin
        if ( S_AXI_ARESETN == 1'b0 ) begin
            axi_bvalid <= 0;
            axi_bresp  <= 2'b0;
        end else begin
            if (axi_awready && S_AXI_AWVALID && ~axi_bvalid && axi_wready && S_AXI_WVALID) begin
                axi_bvalid <= 1'b1;
                axi_bresp  <= 2'b0;
            end else if (S_AXI_BREADY && axi_bvalid) begin
                axi_bvalid <= 1'b0;
            end
        end
    end

    always @( posedge S_AXI_ACLK ) begin
        if ( S_AXI_ARESETN == 1'b0 ) begin
            axi_arready <= 1'b0;
            axi_araddr  <= 0;
        end else begin
            if (~axi_arready && S_AXI_ARVALID) begin
                axi_arready <= 1'b1;
                axi_araddr  <= S_AXI_ARADDR;
            end else begin
                axi_arready <= 1'b0;
            end
        end
    end

    always @( posedge S_AXI_ACLK ) begin
        if ( S_AXI_ARESETN == 1'b0 ) begin
            axi_rvalid <= 0;
            axi_rresp  <= 0;
        end else begin
            if (axi_arready && S_AXI_ARVALID && ~axi_rvalid) begin
                axi_rvalid <= 1'b1;
                axi_rresp  <= 2'b0;
            end else if (axi_rvalid && S_AXI_RREADY) begin
                axi_rvalid <= 1'b0;
            end
        end
    end

    assign slv_reg_rden = axi_arready & S_AXI_ARVALID & ~axi_rvalid;

    always @( posedge S_AXI_ACLK ) begin
        if ( S_AXI_ARESETN == 1'b0 )
            axi_rdata <= 0;
        else if (slv_reg_rden)
            axi_rdata <= reg_data_out;
    end

    // ------------------------------------------------------------------
    // user logic: registers
    // ------------------------------------------------------------------
    localparam [4:0] A_CTRL = 5'h00, A_STATUS = 5'h01, A_CFG = 5'h02, A_N_IN = 5'h03,
                     A_N_OUT = 5'h04, A_W_BASE = 5'h05, A_B_BASE = 5'h06, A_SHIFT = 5'h07,
                     A_W_PTR = 5'h08, A_W_DATA = 5'h09, A_W_DATA2 = 5'h0A,
                     A_X_PTR = 5'h0B, A_X_DATA = 5'h0C, A_X_DATA2 = 5'h0D,
                     A_B_PTR = 5'h0E, A_B_DATA = 5'h0F, A_R_PTR = 5'h10, A_R_DATA = 5'h11,
                     A_CYCLES = 5'h12, A_ID = 5'h13, A_SCRATCH = 5'h14, A_PARAMS = 5'h15;

    wire [4:0] wsel = axi_awaddr[ADDR_LSB+OPT_MEM_ADDR_BITS:ADDR_LSB];
    wire [4:0] rsel = axi_araddr[ADDR_LSB+OPT_MEM_ADDR_BITS:ADDR_LSB];

    reg  [3:0]          cfg;
    reg  [10:0]         n_in;
    reg  [7:0]          n_out;
    reg  [WADDR_W-1:0]  w_base;
    reg  [6:0]          b_base;
    reg  [5:0]          shift;
    reg  [7:0]          w_lane;
    reg  [WADDR_W-1:0]  w_ptr;
    reg  [9:0]          x_ptr;
    reg  [6:0]          b_ptr;
    reg  [5:0]          r_ptr;
    reg  [31:0]         scratch;
    reg                 start, done_flag;

    // memory write strobes (registered; a DATA2 write takes two cycles)
    reg                 w_we, x_we, b_we;
    reg  [WADDR_W-1:0]  w_wa;
    reg  [9:0]          x_wa;
    reg  [6:0]          b_wa;
    reg  [15:0]         w_wd, x_wd;
    reg  [31:0]         b_wd;
    reg                 w_pend, x_pend;     // high half of a DATA2 write still to go
    reg  [15:0]         w_hi, x_hi;

    wire                busy, done_pulse;
    wire [31:0]         cycles, r_data;

    always @( posedge S_AXI_ACLK ) begin
        if ( S_AXI_ARESETN == 1'b0 ) begin
            cfg <= 0; n_in <= 0; n_out <= 0; w_base <= 0; b_base <= 0; shift <= 0;
            w_lane <= 0; w_ptr <= 0; x_ptr <= 0; b_ptr <= 0; r_ptr <= 0; scratch <= 0;
            start <= 1'b0; done_flag <= 1'b0;
            w_we <= 1'b0; x_we <= 1'b0; b_we <= 1'b0; w_pend <= 1'b0; x_pend <= 1'b0;
            w_wa <= 0; x_wa <= 0; b_wa <= 0; w_wd <= 0; x_wd <= 0; b_wd <= 0; w_hi <= 0; x_hi <= 0;
        end else begin
            start <= 1'b0;
            w_we  <= 1'b0;
            x_we  <= 1'b0;
            b_we  <= 1'b0;
            if (done_pulse) done_flag <= 1'b1;

            // second half of a paired write
            if (w_pend) begin
                w_we <= 1'b1; w_wa <= w_wa + 1'b1; w_wd <= w_hi; w_pend <= 1'b0;
            end
            if (x_pend) begin
                x_we <= 1'b1; x_wa <= x_wa + 1'b1; x_wd <= x_hi; x_pend <= 1'b0;
            end

            if (slv_reg_wren) begin
                case (wsel)
                A_CTRL:    if (S_AXI_WDATA[0]) begin start <= 1'b1; done_flag <= 1'b0; end
                A_CFG:     cfg     <= S_AXI_WDATA[3:0];
                A_N_IN:    n_in    <= S_AXI_WDATA[10:0];
                A_N_OUT:   n_out   <= S_AXI_WDATA[7:0];
                A_W_BASE:  w_base  <= S_AXI_WDATA[WADDR_W-1:0];
                A_B_BASE:  b_base  <= S_AXI_WDATA[6:0];
                A_SHIFT:   shift   <= S_AXI_WDATA[5:0];
                A_W_PTR:   begin w_lane <= S_AXI_WDATA[31:24]; w_ptr <= S_AXI_WDATA[WADDR_W-1:0]; end
                A_W_DATA:  begin w_we <= 1'b1; w_wa <= w_ptr; w_wd <= S_AXI_WDATA[15:0]; w_ptr <= w_ptr + 1'b1; end
                A_W_DATA2: begin w_we <= 1'b1; w_wa <= w_ptr; w_wd <= S_AXI_WDATA[15:0];
                                 w_hi <= S_AXI_WDATA[31:16]; w_pend <= 1'b1; w_ptr <= w_ptr + 2'd2; end
                A_X_PTR:   x_ptr   <= S_AXI_WDATA[9:0];
                A_X_DATA:  begin x_we <= 1'b1; x_wa <= x_ptr; x_wd <= S_AXI_WDATA[15:0]; x_ptr <= x_ptr + 1'b1; end
                A_X_DATA2: begin x_we <= 1'b1; x_wa <= x_ptr; x_wd <= S_AXI_WDATA[15:0];
                                 x_hi <= S_AXI_WDATA[31:16]; x_pend <= 1'b1; x_ptr <= x_ptr + 2'd2; end
                A_B_PTR:   b_ptr   <= S_AXI_WDATA[6:0];
                A_B_DATA:  begin b_we <= 1'b1; b_wa <= b_ptr; b_wd <= S_AXI_WDATA; b_ptr <= b_ptr + 1'b1; end
                A_R_PTR:   r_ptr   <= S_AXI_WDATA[5:0];
                A_SCRATCH: scratch <= S_AXI_WDATA;
                default: ;
                endcase
            end

            // R_DATA reads advance the result pointer
            if (slv_reg_rden && rsel == A_R_DATA)
                r_ptr <= r_ptr + 1'b1;
        end
    end

    // read multiplexer: hardware-owned values come straight from the core
    always @(*) begin
        case (rsel)
        A_STATUS:  reg_data_out = {30'd0, done_flag, busy};
        A_CFG:     reg_data_out = {28'd0, cfg};
        A_N_IN:    reg_data_out = {21'd0, n_in};
        A_N_OUT:   reg_data_out = {24'd0, n_out};
        A_W_BASE:  reg_data_out = {{(32-WADDR_W){1'b0}}, w_base};
        A_B_BASE:  reg_data_out = {25'd0, b_base};
        A_SHIFT:   reg_data_out = {26'd0, shift};
        A_W_PTR:   reg_data_out = {w_lane, {(24-WADDR_W){1'b0}}, w_ptr};
        A_X_PTR:   reg_data_out = {22'd0, x_ptr};
        A_B_PTR:   reg_data_out = {25'd0, b_ptr};
        A_R_PTR:   reg_data_out = {26'd0, r_ptr};
        A_R_DATA:  reg_data_out = r_data;
        A_CYCLES:  reg_data_out = cycles;
        A_ID:      reg_data_out = 32'h4D4C5031;
        A_SCRATCH: reg_data_out = scratch;
        A_PARAMS:  reg_data_out = {16'd0, WADDR_W[7:0], P[7:0]};
        default:   reg_data_out = 32'd0;
        endcase
    end

    mlp_dense_core #(.P(P), .WADDR_W(WADDR_W)) core (
        .clk(S_AXI_ACLK), .rstn(S_AXI_ARESETN),
        .start(start), .cfg_n_in(n_in), .cfg_n_out(n_out), .cfg_w_base(w_base),
        .cfg_b_base(b_base), .cfg_shift(shift),
        .cfg_relu(cfg[0]), .cfg_bias(cfg[1]), .cfg_src_h(cfg[2]), .cfg_dst_h(cfg[3]),
        .busy(busy), .done(done_pulse), .cycles(cycles),
        .w_we(w_we), .w_lane(w_lane), .w_addr(w_wa), .w_data(w_wd),
        .x_we(x_we), .x_addr(x_wa), .x_data(x_wd),
        .b_we(b_we), .b_addr(b_wa), .b_data(b_wd),
        .r_addr(r_ptr), .r_data(r_data)
    );

endmodule
