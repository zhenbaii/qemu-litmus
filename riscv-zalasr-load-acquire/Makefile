BUILD_DIR ?= build

CC ?= cc
RV32_CC ?= riscv32-linux-gnu-gcc
RV64_CC ?= riscv64-linux-gnu-gcc
ARMV7_CC ?= arm-linux-gnueabi-gcc
AARCH64_CC ?= aarch64-linux-gnu-gcc

CFLAGS ?= -O2 -Wall -Wextra -Werror -pthread
STATIC_LDFLAGS ?= -static

RV32_BIN := $(BUILD_DIR)/zalasr_litmus_rv32
RV64_BIN := $(BUILD_DIR)/zalasr_litmus_rv64
NATIVE_BIN := $(BUILD_DIR)/native_litmus
NATIVE_ARMV7_BIN := $(BUILD_DIR)/native_litmus_armv7
NATIVE_AARCH64_BIN := $(BUILD_DIR)/native_litmus_aarch64

.PHONY: all rv32 rv64 native native-armv7 native-aarch64 cross clean

all: rv32 rv64 native

rv32: $(RV32_BIN)

rv64: $(RV64_BIN)

native: $(NATIVE_BIN)

native-armv7: $(NATIVE_ARMV7_BIN)

native-aarch64: $(NATIVE_AARCH64_BIN)

cross: rv32 rv64 native-armv7 native-aarch64

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(RV32_BIN): zalasr_litmus.c | $(BUILD_DIR)
	$(RV32_CC) $(CFLAGS) $(STATIC_LDFLAGS) -o $@ $<

$(RV64_BIN): zalasr_litmus.c | $(BUILD_DIR)
	$(RV64_CC) $(CFLAGS) $(STATIC_LDFLAGS) -o $@ $<

$(NATIVE_BIN): native_litmus.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $<

$(NATIVE_ARMV7_BIN): native_litmus.c | $(BUILD_DIR)
	$(ARMV7_CC) $(CFLAGS) -march=armv7-a -mfloat-abi=soft $(STATIC_LDFLAGS) -o $@ $<

$(NATIVE_AARCH64_BIN): native_litmus.c | $(BUILD_DIR)
	$(AARCH64_CC) $(CFLAGS) $(STATIC_LDFLAGS) -o $@ $<

clean:
	rm -rf $(BUILD_DIR)
