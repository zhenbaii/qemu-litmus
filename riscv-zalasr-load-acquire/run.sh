#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

HOST_ARCH=$(uname -m)
case "$HOST_ARCH" in
    arm*) GUEST=rv32 ;;
    *)    GUEST=rv64 ;;
esac

if [ -d "$SCRIPT_DIR/build" ]; then
    BUILD_DIR="$SCRIPT_DIR/build"
else
    BUILD_DIR="$SCRIPT_DIR"
fi

QEMU_DIR=""
QEMU_NAME=""
VERSION="orig"
ITERATIONS=200000
RUN_NATIVE=1
NATIVE_ONLY=0

usage() {
    cat <<EOF
Usage: $(basename -- "$0") [OPTIONS]

Run RISC-V Zalasr store-buffering (sw; lw.aqrl) litmus probe against original
and/or patched QEMU user-mode binaries.

Options:
  -v, --version {orig|patched|both}
                        Select QEMU binary version (default: orig)
                        Aliases: orig|base, patched|fixed
      --orig            Shortcut for --version orig
      --patched         Shortcut for --version patched
      --both            Shortcut for --version both
  -g, --guest {rv32|rv64}
                        Select RISC-V guest target (default: $GUEST on $HOST_ARCH)
  -n, --iterations N    Iterations per phase (default: $ITERATIONS)
      --qemu-name NAME  Base QEMU binary name <xxx> (runs <xxx> and/or <xxx>-patched;
                        default: qemu-riscv32 for rv32, qemu-riscv64 for rv64)
      --qemu-dir DIR    Directory containing QEMU binaries (default: BUILD_DIR)
      --build-dir DIR   Directory containing litmus binaries
                        (default: ./build if present, otherwise script directory)
      --no-native       Skip native host hardware baseline
      --native-only     Run only native host hardware baseline
  -h, --help            Show this help message and exit

Expected QEMU binary naming in QEMU_DIR:
  Original : <QEMU_DIR>/<xxx>
  Patched  : <QEMU_DIR>/<xxx>-patched
EOF
}

need_arg() {
    if [ "$#" -lt 2 ] || [ -z "$2" ]; then
        echo "ERROR: option $1 requires an argument" >&2
        exit 2
    fi
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        -v|--version)
            need_arg "$@"
            VERSION=$2
            shift 2
            ;;
        --orig)    VERSION="orig"; shift ;;
        --patched) VERSION="patched"; shift ;;
        --both)    VERSION="both"; shift ;;
        -g|--guest)
            need_arg "$@"
            GUEST=$2
            shift 2
            ;;
        -n|--iterations)
            need_arg "$@"
            ITERATIONS=$2
            shift 2
            ;;
        --qemu-name)
            need_arg "$@"
            QEMU_NAME=$2
            shift 2
            ;;
        --qemu-dir)
            need_arg "$@"
            QEMU_DIR=$2
            shift 2
            ;;
        --build-dir)
            need_arg "$@"
            BUILD_DIR=$2
            shift 2
            ;;
        --no-native)   RUN_NATIVE=0; shift ;;
        --native-only) NATIVE_ONLY=1; RUN_NATIVE=1; shift ;;
        -h|--help)     usage; exit 0 ;;
        *)
            echo "ERROR: unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

case "$VERSION" in
    orig|base)     VERSION="orig" ;;
    patched|fixed) VERSION="patched" ;;
    both)          VERSION="both" ;;
    *)
        echo "ERROR: invalid --version '$VERSION' (expected orig|patched|both)" >&2
        exit 2
        ;;
esac

case "$GUEST" in
    rv32|rv64) ;;
    *)
        echo "ERROR: invalid --guest '$GUEST' (expected rv32|rv64)" >&2
        exit 2
        ;;
esac

case "$ITERATIONS" in
    ''|*[!0-9]*|0)
        echo "ERROR: invalid --iterations '$ITERATIONS' (expected positive integer)" >&2
        exit 2
        ;;
esac

if [ -z "$QEMU_DIR" ]; then
    QEMU_DIR=$BUILD_DIR
fi

if [ -z "$QEMU_NAME" ]; then
    case "$GUEST" in
        rv32) QEMU_NAME="qemu-riscv32" ;;
        rv64) QEMU_NAME="qemu-riscv64" ;;
    esac
fi

LITMUS_BIN="$BUILD_DIR/litmus_${GUEST}"
QEMU_ORIG_BIN="$QEMU_DIR/$QEMU_NAME"
QEMU_PATCHED_BIN="$QEMU_DIR/${QEMU_NAME}-patched"

find_native_bin() {
    if [ -x "$BUILD_DIR/litmus_native" ]; then
        printf '%s\n' "$BUILD_DIR/litmus_native"
        return 0
    fi
    case "$HOST_ARCH" in
        aarch64|arm64)
            [ -x "$BUILD_DIR/litmus_aarch64" ] && { printf '%s\n' "$BUILD_DIR/litmus_aarch64"; return 0; }
            ;;
        arm*)
            [ -x "$BUILD_DIR/litmus_armv7" ] && { printf '%s\n' "$BUILD_DIR/litmus_armv7"; return 0; }
            ;;
    esac
    return 1
}

NATIVE_BIN=""
if [ "$RUN_NATIVE" -eq 1 ]; then
    if NATIVE_BIN=$(find_native_bin); then
        :
    elif [ "$NATIVE_ONLY" -eq 1 ]; then
        echo "ERROR: native binary not found in $BUILD_DIR (run 'make native' or 'make native-aarch64')" >&2
        exit 1
    else
        RUN_NATIVE=0
    fi
fi

if [ "$NATIVE_ONLY" -eq 0 ]; then
    if [ ! -x "$LITMUS_BIN" ]; then
        echo "ERROR: guest binary not found or not executable: $LITMUS_BIN" >&2
        echo "       Run 'make $GUEST' first or specify --build-dir." >&2
        exit 1
    fi
    if [ "$VERSION" = "orig" ] || [ "$VERSION" = "both" ]; then
        [ -x "$QEMU_ORIG_BIN" ] || { echo "ERROR: original QEMU binary not found: $QEMU_ORIG_BIN" >&2; exit 1; }
    fi
    if [ "$VERSION" = "patched" ] || [ "$VERSION" = "both" ]; then
        [ -x "$QEMU_PATCHED_BIN" ] || { echo "ERROR: patched QEMU binary not found: $QEMU_PATCHED_BIN" >&2; exit 1; }
    fi
fi

printf 'Host: '
uname -a

if [ "$RUN_NATIVE" -eq 1 ]; then
    echo "=== Native baseline ($NATIVE_BIN) ==="
    "$NATIVE_BIN" "$ITERATIONS"
fi

if [ "$NATIVE_ONLY" -eq 1 ]; then
    exit 0
fi

run_qemu() {
    label=$1
    qemu_bin=$2
    echo "=== QEMU [$label] ($qemu_bin | -cpu ${GUEST},zalasr=true,ztso=false) ==="
    "$qemu_bin" --version | head -n 1
    "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$ITERATIONS"
}

case "$VERSION" in
    orig)    run_qemu "orig" "$QEMU_ORIG_BIN" ;;
    patched) run_qemu "patched" "$QEMU_PATCHED_BIN" ;;
    both)    run_qemu "orig" "$QEMU_ORIG_BIN"; run_qemu "patched" "$QEMU_PATCHED_BIN" ;;
esac
