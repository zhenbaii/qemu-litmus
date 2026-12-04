# riscv-zalasr-load-acquire

Multi-threaded litmus probe for testing QEMU RISC-V Zalasr load-acquire-release (`lw.aqrl` / `lb.aqrl`) ordering against preceding memory accesses.

Test modes:

- `sb`: Store Buffering (`sw own=1; lw.aqrl other`, forbidden outcome: `00`)
- `sb_stb`: Two preceding stores to fill the store buffer + `sw own=1; lw.aqrl other` (forbidden outcome: `00`)
- `sb_byte`: Byte-width variant (`2` stores + `sb own=1; lb.aqrl other`, forbidden outcome: `00`)
- `mp`: Message Passing (`W0: sw x; fence w,w; sw y` | `W1: lw y; lw.aqrl x`, forbidden outcome: `10`)

Each mode runs both variants:

- `RAW`: Tested instruction sequence alone (no extra barrier)
- `CTRL`: Control run with an explicit full barrier (`fence rw, rw` on RISC-V; `dmb ish` / `mfence` on native baseline)

## Files

| File / Directory | Purpose |
| :--- | :--- |
| `zalasr_litmus.c` | RISC-V Zalasr guest litmus suite (standard C + `pthread`, `.insn` encodings for `lw.aqrl` / `lb.aqrl`, RV32 and RV64 compatible, optional `stress` threads) |
| `native_litmus.c` | Native host hardware baseline probe (supports `AArch64`, `ARMv7`, and `x86_64`) |
| `Makefile` | Builds guest and native binaries into `build/` |
| `run.sh` | Runner script supporting version switching between `<xxx>` and `<xxx>-patched` |
| `build/` | Build output directory (gitignored); also the default directory for QEMU binaries |

## Build

All build artifacts are placed under `build/`:

```sh
# Build RV32/RV64 guest binaries and host-native binary
make

# Build individual targets
make rv32            # -> build/zalasr_litmus_rv32
make rv64            # -> build/zalasr_litmus_rv64
make native          # -> build/native_litmus
make native-aarch64  # -> build/native_litmus_aarch64 (static cross build)
make native-armv7    # -> build/native_litmus_armv7   (static cross build)

# Remove build/ directory (back up manually copied QEMU binaries first or use --qemu-dir)
make clean
```

Toolchain variables can be overridden on the command line:

```sh
RV64_CC=riscv64-linux-gnu-gcc AARCH64_CC=aarch64-linux-gnu-gcc make rv64 native-aarch64
```

## QEMU Binary Naming Convention

Place the QEMU user-mode binaries to compare in `build/` (or specify another directory via `--qemu-dir`) using the fixed naming pattern:

- **Original**: `<xxx>`
- **Patched**: `<xxx>-patched`

By default `<xxx>` follows `--guest`:

- `--guest rv64`: `build/qemu-riscv64` and `build/qemu-riscv64-patched`
- `--guest rv32`: `build/qemu-riscv32` and `build/qemu-riscv32-patched`

Use `--qemu-name <name>` to override `<xxx>` (for example `my-qemu` / `my-qemu-patched`).

## Running (`run.sh`)

```sh
# Run original QEMU binary (defaults to guest=rv64 on non-arm* hosts, guest=rv32 on arm* hosts)
./run.sh -v orig

# Run patched QEMU binary (<xxx>-patched)
./run.sh -v patched

# Run side-by-side comparison (original then patched)
./run.sh -v both -n 200000

# Explicitly select guest ISA on AArch64 hosts
./run.sh -v both -g rv64 -n 500000
./run.sh -v both -g rv32 -n 500000

# Run a single test mode without native baseline
./run.sh -v both -m sb_stb -n 1000000 --no-native

# Use custom binary directory and name prefix
./run.sh -v both --qemu-dir /path/to/bins --qemu-name qemu-riscv64
```

Key options:

- `-v, --version {orig|patched|both}`: Run `<xxx>`, `<xxx>-patched`, or both in sequence (shortcuts: `--orig`, `--patched`, `--both`).
- `-g, --guest {rv32|rv64}`: Select guest binary (`zalasr_litmus_rv32` or `zalasr_litmus_rv64`).
- `-n, --iterations N`: Iterations per case (default: `200000`).
- `-m, --mode {all|sb|sb_stb|sb_byte|mp}`: Run all modes or a specific mode.
- `--qemu-name NAME`: Override `<xxx>` prefix (`<xxx>` / `<xxx>-patched`).
- `--qemu-dir DIR`: Directory containing QEMU binaries (default: `BUILD_DIR`, i.e. `./build`).
- `--build-dir DIR`: Directory containing litmus binaries.
- `--no-native` / `--native-only`: Skip or run only the native host baseline.
