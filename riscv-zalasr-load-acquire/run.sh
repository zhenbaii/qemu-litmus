#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

HOST_ARCH=$(uname -m)
case "$HOST_ARCH" in
    arm*) GUEST=rv32 ;;
    *)    GUEST=rv64 ;;
esac

if [ -d "$SCRIPT_DIR/build" ]; then
    DEFAULT_BUILD_DIR="$SCRIPT_DIR/build"
else
    DEFAULT_BUILD_DIR="$SCRIPT_DIR"
fi

BUILD_DIR=$DEFAULT_BUILD_DIR
QEMU_DIR=""
QEMU_NAME=""
VERSION="orig"
ITERATIONS=200000
MODE="all"
RUN_NATIVE=1
NATIVE_ONLY=0

usage() {
    cat <<EOF
Usage: $(basename -- "$0") [OPTIONS]

Run RISC-V Zalasr load-acquire (.aqrl) litmus tests against original and/or
patched QEMU user-mode binaries.

Options:
  -v, --version {orig|patched|both}
                        Select QEMU binary version (default: orig)
                        Aliases: orig|base, patched|fixed
      --orig            Shortcut for --version orig
      --patched         Shortcut for --version patched
      --both            Shortcut for --version both
  -g, --guest {rv32|rv64}
                        Select RISC-V guest target (default: $GUEST on $HOST_ARCH)
  -n, --iterations N    Iterations per test case (default: $ITERATIONS)
  -m, --mode {all|sb|sb_stb|sb_byte|mp}
                        Litmus mode to execute (default: all)
      --qemu-name NAME  Base QEMU binary name <xxx> (runs <xxx> and/or <xxx>-patched;
                        default: qemu-riscv32 for rv32, qemu-riscv64 for rv64)
      --qemu-dir DIR    Directory containing QEMU binaries (default: BUILD_DIR)
      --build-dir DIR   Directory containing compiled litmus binaries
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
        --orig)
            VERSION="orig"
            shift
            ;;
        --patched)
            VERSION="patched"
            shift
            ;;
        --both)
            VERSION="both"
            shift
            ;;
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
        -m|--mode)
            need_arg "$@"
            MODE=$2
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
        --no-native)
            RUN_NATIVE=0
            shift
            ;;
        --native-only)
            NATIVE_ONLY=1
            RUN_NATIVE=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "ERROR: unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

case "$VERSION" in
    orig|base)    VERSION="orig" ;;
    patched|fixed) VERSION="patched" ;;
    both)         VERSION="both" ;;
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

case "$MODE" in
    all|sb|sb_stb|sb_byte|mp) ;;
    *)
        echo "ERROR: invalid --mode '$MODE' (expected all|sb|sb_stb|sb_byte|mp)" >&2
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

LITMUS_BIN="$BUILD_DIR/zalasr_litmus_${GUEST}"
QEMU_ORIG_BIN="$QEMU_DIR/$QEMU_NAME"
QEMU_PATCHED_BIN="$QEMU_DIR/${QEMU_NAME}-patched"

find_native_bin() {
    if [ -x "$BUILD_DIR/native_litmus" ]; then
        printf '%s\n' "$BUILD_DIR/native_litmus"
        return 0
    fi
    case "$HOST_ARCH" in
        aarch64|arm64)
            if [ -x "$BUILD_DIR/native_litmus_aarch64" ]; then
                printf '%s\n' "$BUILD_DIR/native_litmus_aarch64"
                return 0
            fi
            ;;
        arm*)
            if [ -x "$BUILD_DIR/native_litmus_armv7" ]; then
                printf '%s\n' "$BUILD_DIR/native_litmus_armv7"
                return 0
            fi
            ;;
    esac
    return 1
}

NATIVE_BIN=""
if [ "$RUN_NATIVE" -eq 1 ]; then
    if NATIVE_BIN=$(find_native_bin); then
        :
    elif [ "$NATIVE_ONLY" -eq 1 ]; then
        echo "ERROR: native baseline binary not found in $BUILD_DIR (build with 'make native' or 'make native-aarch64')" >&2
        exit 1
    else
        RUN_NATIVE=0
    fi
fi

if [ "$NATIVE_ONLY" -eq 0 ]; then
    if [ ! -x "$LITMUS_BIN" ]; then
        echo "ERROR: guest litmus binary not found or not executable: $LITMUS_BIN" >&2
        echo "       Run 'make $GUEST' first or specify --build-dir." >&2
        exit 1
    fi
    if [ "$VERSION" = "orig" ] || [ "$VERSION" = "both" ]; then
        if [ ! -x "$QEMU_ORIG_BIN" ]; then
            echo "ERROR: original QEMU binary not found or not executable: $QEMU_ORIG_BIN" >&2
            exit 1
        fi
    fi
    if [ "$VERSION" = "patched" ] || [ "$VERSION" = "both" ]; then
        if [ ! -x "$QEMU_PATCHED_BIN" ]; then
            echo "ERROR: patched QEMU binary not found or not executable: $QEMU_PATCHED_BIN" >&2
            exit 1
        fi
    fi
fi

run_native_suite() {
    echo ""
    echo "=== Native host baseline ($NATIVE_BIN) ==="
    if [ "$MODE" = "all" ]; then
        "$NATIVE_BIN" sb     0 "$ITERATIONS" 0
        "$NATIVE_BIN" sb     1 "$ITERATIONS" 0
        "$NATIVE_BIN" sb_stb 0 "$ITERATIONS" 1
        "$NATIVE_BIN" sb_stb 1 "$ITERATIONS" 1
        "$NATIVE_BIN" mp     0 "$ITERATIONS" 1
        "$NATIVE_BIN" mp     1 "$ITERATIONS" 1
    elif [ "$MODE" = "sb_byte" ]; then
        echo "[skip] native_litmus does not implement sb_byte mode"
    else
        "$NATIVE_BIN" "$MODE" 0 "$ITERATIONS" 0
        "$NATIVE_BIN" "$MODE" 1 "$ITERATIONS" 0
        "$NATIVE_BIN" "$MODE" 0 "$ITERATIONS" 1
        "$NATIVE_BIN" "$MODE" 1 "$ITERATIONS" 1
    fi
}

run_qemu_suite() {
    label=$1
    qemu_bin=$2
    echo ""
    echo "=== QEMU [$label] ($qemu_bin | guest=$GUEST | -cpu ${GUEST},zalasr=true,ztso=false) ==="
    "$qemu_bin" --version | head -n 1
    if [ "$MODE" = "all" ]; then
        for tc in sb sb_stb sb_byte mp; do
            "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$tc" 0 "$ITERATIONS" 0
            "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$tc" 1 "$ITERATIONS" 0
        done
        for tc in sb_stb sb_byte mp; do
            "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$tc" 0 "$ITERATIONS" 1
            "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$tc" 1 "$ITERATIONS" 1
        done
    else
        "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$MODE" 0 "$ITERATIONS" 0
        "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$MODE" 1 "$ITERATIONS" 0
        "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$MODE" 0 "$ITERATIONS" 1
        "$qemu_bin" -cpu "${GUEST},zalasr=true,ztso=false" "$LITMUS_BIN" "$MODE" 1 "$ITERATIONS" 1
    fi
}

printf 'Host: '
uname -a
cat <<'EOF'
Legend (RAW = tested instruction sequence alone; CTRL = explicit fence/dmb added):
  sb      : sw own=1; lw.aqrl other           (forbidden: 00)
  sb_stb  : 2 STB stores + sw own=1; lw.aqrl  (forbidden: 00)
  sb_byte : 2 STB stores + sb own=1; lb.aqrl  (forbidden: 00)
  mp      : W0: sw x; fence w,w; sw y  |  W1: lw y; lw.aqrl x  (forbidden: 10)
EOF

if [ "$RUN_NATIVE" -eq 1 ]; then
    run_native_suite
elif [ "$NATIVE_ONLY" -eq 0 ] && [ -n "$QEMU_DIR" ]; then
    :
fi

if [ "$NATIVE_ONLY" -eq 1 ]; then
    exit 0
fi

case "$VERSION" in
    orig)
        run_qemu_suite "orig" "$QEMU_ORIG_BIN"
        ;;
    patched)
        run_qemu_suite "patched" "$QEMU_PATCHED_BIN"
        ;;
    both)
        run_qemu_suite "orig" "$QEMU_ORIG_BIN"
        run_qemu_suite "patched" "$QEMU_PATCHED_BIN"
        ;;
esac
