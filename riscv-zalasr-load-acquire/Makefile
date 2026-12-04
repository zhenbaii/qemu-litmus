BUILD_DIR ?= build

CC ?= cc
RV32_CC ?= riscv32-linux-gnu-gcc
RV64_CC ?= riscv64-linux-gnu-gcc

CFLAGS ?= -O2 -Wall -Wextra -Werror -pthread
LDFLAGS ?=
STATIC_LDFLAGS ?= -static

RV32_BIN := $(BUILD_DIR)/litmus_rv32
RV64_BIN := $(BUILD_DIR)/litmus_rv64
NATIVE_BIN := $(BUILD_DIR)/litmus_native

.PHONY: all rv32 rv64 native clean

all: rv64 native

rv32: $(RV32_BIN)

rv64: $(RV64_BIN)

native: $(NATIVE_BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(RV32_BIN): litmus.c | $(BUILD_DIR)
	$(RV32_CC) $(CFLAGS) $(STATIC_LDFLAGS) -o $@ $<

$(RV64_BIN): litmus.c | $(BUILD_DIR)
	$(RV64_CC) $(CFLAGS) $(STATIC_LDFLAGS) -o $@ $<

$(NATIVE_BIN): litmus.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

clean:
	rm -rf $(BUILD_DIR)
