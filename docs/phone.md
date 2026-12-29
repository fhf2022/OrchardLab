# 鸿蒙手机实验记录

## P1 · 原生宿主

2026-12-30（北京时间），PLR-AL30，HarmonyOS 7.0.0.130、API 26，HongMeng Kernel 1.13.0，AArch64。DevEco Native SDK 26.0.0.105，签名 Debug HAP，应用清单不申请额外权限。只使用 HDC 指定的手机。用系统默认的子进程选项进行一次启动测试，如果系统拒绝，则在应用内单独运行不启动客体的基础检查。

首次安装带分段检查的版本，再执行四次冷启动。五次结果一致。

| 检查 | 实测 | 对移植的影响 |
| --- | --- | --- |
| 原生子进程 | 支持查询返回 false，启动返回 16010004 | 系统关闭多进程模式，子进程入口没有运行。跨进程共享页与子进程通信尚未验证 |
| 核心动态库 | dlopen、查找入口、调用成功 | 仅证实主进程能运行基础原生逻辑 |
| 页大小和原子操作 | 宿主页 4096 字节，存在 ARM64 LSE | 满足相关基础条件 |
| Darwin rusage | 144 字节，最大驻留值换算和尾部哨兵符合预期 | 通过本地 ABI 回归测试 |
| 整段虚拟地址 | [4, 96) GiB 返回 EEXIST (17) | 上游完整预留假设在 ArkTS 主进程不成立。与磁盘不足无关 |
| 关键区间分别预留 | 主程序 16 MiB、栈 8 MiB 加保护页、共享缓存起点 4 GiB、共享页 48 KiB、堆 10 GiB 均通过 | 各自仅做 PROT_NONE 预留，逐一释放，不说明可同时驻留 |
| 本进程读取 | process_vm_readv 成功 | 只读本进程测试值 |
| 指针认证 | CPU 报告 PACA，读取控制状态返回 EINVAL (22) | 未改变 PAC 状态，不能据此断言 arm64e 兼容 |
| seccomp | GET_ACTION_AVAIL 返回 TRAP 可用 | 未安装过滤器，未验证系统调用分发 |

早期另做过 HDC shell 独立命令测试，手机拒绝执行，临时文件已移除。表中数据全部来自已签名 HAP 的进程。启动脚本只读取本次运行标记之后的 OrchardLab 日志，有任何 fail 都返回失败，避免把应用安装成功计为内核启动。

上游 [vm.cpp](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/kernel/vm.cpp#L217) 在初始化时需要整段预留，后续重置会重新映射这段地址。不能在宿主 UI 进程中直接调用该重置逻辑。上游 [进程模型](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/docs/architecture.md#core-design) 依赖各进程相互隔离的地址空间。目前不启动 launchd，也不下载固件。

参考华为 [进程模型](https://developer.huawei.com/consumer/cn/doc/harmonyOS-guides/process-model-overview/) 和 [原生子进程错误码](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/capi-native-child-process-h/)。

## P2 · 分段装载和时间服务

同一台手机，2026-12-30（北京时间）。使用 `./scripts/test-phone.ps1 -LayoutOnly -Runs 5`。五轮冷启动都通过 16 项必检，并在每轮留下相同的两条失败记录。必检数量不含额外确认的核心库加载和仅供参考的能力查询。

| 范围 | 实测结果 |
| --- | --- |
| Mach-O 解析 | DevEco 工具链从本仓库 C 文件构建 49,416 字节样本。调用上游 macho.h 辅助函数，解析出 3 个装载段，拒绝两种截断样本 |
| 同时预留 | 主程序、栈、共享缓存抽样区、共享页、堆五处同时用 MAP_FIXED_NOREPLACE 预留。重复占用主程序区返回 EEXIST，全部释放后逐一预留成功 |
| 复制和读回 | 仅对样本段和测试栈页临时开放写入。段写入后改为只读，逐字节比对文件内容与剩余的零填充区。没有可执行映射 |
| BSD | 直接调用上游 gettimeofday，将结果写入测试栈。读回的秒值在宿主两次取时之间，微秒字段在有效范围内 |
| Mach | 直接调用 mach_timebase_info，读回时基 125/3，与上游定义一致 |
| 错误传递 | 传入低于客体可用范围的地址，BSD 返回 Darwin EFAULT |

本阶段只测试自编小样本。虚拟地址预留不需要等量物理内存或磁盘。完整 dyld 共享缓存、客体指令执行、系统调用陷入、跨进程 IPC 和 launchd 仍未验证。分段可用也不允许调用上游会覆盖整段地址的 `vm::reset()`。

调试页通过 `setWindowKeepScreenOn(true)` 申请窗口常亮。系统电源服务确认该窗口持有 SCREEN 锁，系统息屏时长仍为 600 秒。

## P2.1 · ARM64 寄存器分发

增加四项必检，合计 20 项，在同一手机的五轮冷启动中全部通过。上游 `current_thread()` 依赖专用信号栈。普通 N-API 线程不具备这种栈，所以将上游 `trap.cpp` 的分发函数改为接收显式上下文，保留原信号入口和进程退出检查。测试只传入本地构造的 ARM64 寄存器帧，线程指针为空。

| 输入 | 读回 |
| --- | --- |
| x16 = 116 | BSD gettimeofday 直接调用成功，清除预置进位，时间写入指定位置 |
| x16 = 0，x0 = 116 | 间接调用将 x1 作为第一个参数，同样写入时间并清除进位 |
| x16 = -89 | Mach 时基从另一个测试地址读回，返回值 x0 为零 |
| x16 = 116，传入界外地址 | x0 为 Darwin EFAULT，PSTATE.C 从零置一 |

以上只覆盖寄存器分发和服务处理。没有执行 `svc` 或注册 SIGSYS 处理函数。
