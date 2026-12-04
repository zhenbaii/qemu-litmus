# riscv-zalasr-load-acquire

用于验证 QEMU RISC-V TCG 中 Zalasr（`lw.aqrl` / `lb.aqrl`）`load-acquire-release` 内存序语义的多线程 litmus 探针。

核心测试场景（检测前序访存是否会越过 `.aqrl` 读操作乱序）：

- `sb`：Store Buffering（`sw own=1; lw.aqrl other`，禁止结果 `00`）
- `sb_stb`：2 个前序 store 填充 Store Buffer 后执行 `sw own=1; lw.aqrl other`（禁止结果 `00`）
- `sb_byte`：字节访问版本（2 个前序 `sw` + `sb own=1; lb.aqrl other`，禁止结果 `00`）
- `mp`：Message Passing（`W0: sw x; fence w,w; sw y` | `W1: lw y; lw.aqrl x`，禁止结果 `10`）

每个用例均包含：

- `RAW`：仅运行被测指令序列（无额外显式屏障）
- `CTRL`：插入强屏障对照（RISC-V `fence rw, rw`；原生对照为 `dmb ish` / `mfence`）

## 目录结构与文件作用

| 文件 / 目录 | 作用 |
| :--- | :--- |
| `zalasr_litmus.c` | RISC-V Zalasr guest 端多线程 litmus 源码（标准 C + `pthread`，通过 `.insn` 直接编码 `lw.aqrl` / `lb.aqrl`，同时兼容 RV32 / RV64，支持 2 核主测试与多核缓存干扰线程 `stress`） |
| `native_litmus.c` | 宿主机原生对照探针源码（支持 AArch64、ARMv7、x86_64），用于确认宿主机真实硬件在无屏障时确实存在对应乱序窗口 |
| `Makefile` | 构建脚本，所有编译产物统一输出至 `build/` 目录 |
| `run.sh` | 一键对比运行脚本，通过命令行参数选择原版、修复版或双版本对比，并支持切换 guest 架构、测试模式与迭代次数 |
| `build/` | **未纳入 Git 跟踪**：存放编译产物及待测 QEMU 二进制 |

## 构建方法

所有产物都会生成在 `build/` 目录下：

```sh
# 常用构建：同时生成 RV32/RV64 guest 探针及当前宿主机原生探针
make

# 按需单独构建
make rv32            # -> build/zalasr_litmus_rv32
make rv64            # -> build/zalasr_litmus_rv64
make native          # -> build/native_litmus (AArch64 / ARMv7 / x86_64 本机直编)
make native-aarch64  # -> build/native_litmus_aarch64 (交叉编译静态 AArch64 二进制)
make native-armv7    # -> build/native_litmus_armv7   (交叉编译静态 ARMv7 二进制)

# 清理构建目录（注意：会删除整个 build/，若有手动放入的 QEMU 二进制请先备份或用 --qemu-dir 指定外部目录）
make clean
```

可以通过环境变量覆盖编译器名称，例如：

```sh
RV64_CC=riscv64-linux-gnu-gcc AARCH64_CC=aarch64-linux-gnu-gcc make rv64 native-aarch64
```

## QEMU 二进制命名约定

将待测 QEMU user-mode 二进制放入 `build/` 目录（或通过 `--qemu-dir` 指定其他目录），命名固定遵循以下规则：

- **原版（未修复）**：`<xxx>`
- **修复版（已打补丁）**：`<xxx>-patched`

默认 `<xxx>` 随 `--guest` 自动选择：

- `--guest rv64`：默认查找 `build/qemu-riscv64` 与 `build/qemu-riscv64-patched`
- `--guest rv32`：默认查找 `build/qemu-riscv32` 与 `build/qemu-riscv32-patched`

如需自定义前缀（例如 `my-qemu` / `my-qemu-patched`），可传 `--qemu-name my-qemu`。

## 运行方式 (`run.sh`)

```sh
# 仅跑原版 QEMU（非 arm* 宿主机默认 guest=rv64；arm* 宿主机默认 guest=rv32）
./run.sh -v orig

# 仅跑修复版 QEMU（即调用 xxx-patched）
./run.sh -v patched

# 一次跑完 原版 vs 修复版 A/B 对比
./run.sh -v both -n 200000

# 在 AArch64 宿主机上测试 RV64 或 RV32
./run.sh -v both -g rv64 -n 500000
./run.sh -v both -g rv32 -n 500000

# 单独测某一模式（例如 sb_stb）且跳过宿主机原生基线
./run.sh -v both -m sb_stb -n 1000000 --no-native

# 使用自定义目录或自定义二进制前缀
./run.sh -v both --qemu-dir /path/to/bins --qemu-name qemu-riscv64
```

主要参数说明：

- `-v, --version {orig|patched|both}`：选择调用 `xxx`、`xxx-patched` 或依次执行双版本对比（也可用 `--orig` / `--patched` / `--both`）。
- `-g, --guest {rv32|rv64}`：选择 guest 二进制（`zalasr_litmus_rv32` 或 `zalasr_litmus_rv64`）。
- `-n, --iterations N`：每项测试迭代次数，默认 `200000`。
- `-m, --mode {all|sb|sb_stb|sb_byte|mp}`：仅执行指定模式或全部模式。
- `--qemu-name NAME`：自定义 `<xxx>` 前缀（对应 `<xxx>` 与 `<xxx>-patched`）。
- `--qemu-dir DIR`：QEMU 二进制所在目录，默认与 `BUILD_DIR`（`./build`）一致。
- `--build-dir DIR`：litmus 编译产物所在目录（在目标机直接展开运行时也可指向同级目录）。
- `--no-native` / `--native-only`：跳过或仅运行宿主机原生对照探针。
