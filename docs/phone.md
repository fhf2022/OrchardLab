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
