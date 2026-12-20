# verification/Makefile -- rebuild the test vectors from the trained model.
# Run from this folder:  make golden
# The result must be identical to the files already in golden/ (make check).
ROOT   := ..
COMMON := $(ROOT)/software/common
BUILD  := build

.PHONY: all golden check clean
all: check

$(BUILD)/gen_golden: model/gen_golden.c model/mlp_qmodel.h model/mlp_quant.h | $(BUILD)
	gcc -O2 -w -I $(COMMON) -I model -o $@ model/gen_golden.c \
	    $(COMMON)/kann/kann.c $(COMMON)/kann/kautodiff.c $(COMMON)/kann/kann_data.c -lm

golden: $(BUILD)/gen_golden | $(BUILD)/golden
	./$(BUILD)/gen_golden $(COMMON)/mnist-mlp.kan $(COMMON)/ece695r/mnist-test-100.knd $(BUILD)/golden

check: golden
	diff -r -q golden $(BUILD)/golden && echo "test vectors reproduce exactly"

$(BUILD) $(BUILD)/golden:
	mkdir -p $@

clean:
	rm -rf $(BUILD)
