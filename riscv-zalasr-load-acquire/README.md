# riscv-zalasr-load-acquire

Minimal multi-threaded store-buffering probe testing whether RISC-V Zalasr `lw.aqrl` preserves ordering with a preceding store (`sw own=1; lw.aqrl other`, forbidden outcome: `00`).

Each run executes both phases:

- `RAW`: `sw` followed directly by `lw.aqrl` (no extra barrier)
- `CTRL`: `sw` + `__atomic_thread_fence(__ATOMIC_SEQ_CST)` + `lw.aqrl`

## Files

| File | Purpose |
| :--- | :--- |
| `litmus.c` | Single standard C + `pthread` source shared by RISC-V guest and native host builds (only 1 line of inline `.insn` for `lw.aqrl` under `__riscv`; zero inline assembly for native builds) |
| `Makefile` | Compiles guest and native binaries into `build/` |
| `run.sh` | Runner script supporting version switching between `<xxx>` and `<xxx>-patched` |

## Build

Create the `build/` directory (`mkdir -p build`; also created automatically by `make`); all build artifacts are placed under `build/`:

```sh
mkdir -p build

# Default: RV64 guest (requires riscv64-linux-gnu-gcc) + native baseline (uses host cc)
make

# Guest binaries (executed inside QEMU; require RISC-V cross-compilers)
make rv64            # -> build/litmus_rv64    (uses $(RV64_CC), default riscv64-linux-gnu-gcc)
make rv32            # -> build/litmus_rv32    (uses $(RV32_CC), requires riscv32-linux-gnu-gcc)

# Native baseline binaries (executed directly on host hardware, without QEMU)
make native          # -> build/litmus_native  (local host cc; use this when building on AArch64 directly)
make native-aarch64  # -> build/litmus_aarch64 (static cross build for copying to an AArch64 host)
make native-armv7    # -> build/litmus_armv7   (static cross build for copying to an ARMv7 board)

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

# Skip native baseline
./run.sh -v both --no-native

# Use custom binary directory and name prefix
./run.sh -v both --qemu-dir /path/to/bins --qemu-name qemu-riscv64
```

Key options:

- `-v, --version {orig|patched|both}`: Run `<xxx>`, `<xxx>-patched`, or both in sequence (shortcuts: `--orig`, `--patched`, `--both`).
- `-g, --guest {rv32|rv64}`: Select guest binary (`litmus_rv32` or `litmus_rv64`).
- `-n, --iterations N`: Iterations per phase (default: `200000`).
- `--qemu-name NAME`: Override `<xxx>` prefix (`<xxx>` / `<xxx>-patched`).
- `--qemu-dir DIR`: Directory containing QEMU binaries (default: `BUILD_DIR`, i.e. `./build`).
- `--build-dir DIR`: Directory containing litmus binaries.
- `--no-native` / `--native-only`: Skip or run only the native host baseline.
