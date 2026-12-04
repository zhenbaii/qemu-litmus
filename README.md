# qemu-litmus

用于验证和复现 QEMU TCG 内存模型与指令序语义的独立轻量级 litmus 探针集合（仅包含源码与运行脚本，构建产物默认输出到各自子目录的 `build/` 下且不纳入 Git 版本控制）。

## 目录索引

- [riscv-zalasr-load-acquire](./riscv-zalasr-load-acquire/README.md)：验证 RISC-V Zalasr `lw.aqrl` / `lb.aqrl`（load-acquire-release）与前序访存序约束的多线程 litmus 测试套件，附带宿主机原生对照探针，用于对比原版与修复版 QEMU。
