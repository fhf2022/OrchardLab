# 果园实验室 · OrchardLab

在鸿蒙手机上研究 iOS 用户空间的兼容性。工程以原生 HAP、ArkTS、HarmonyOS Native SDK 和 C++20 实现，基于 [tiann/iDroid](https://github.com/tiann/iDroid) 的用户态内核。仅使用原生鸿蒙进程，不依赖 Android 兼容容器。

[技术选择与公开项目对比](docs/port.md) · [手机验证记录](docs/phone.md)

## P0 · 交叉编译

Windows 上安装 DevEco Studio 和 Git 后，在项目根目录用 PowerShell 7 运行 `./scripts/build-core.ps1`。脚本将上游下载到 `vendor/idroid`，核对 `upstream.lock` 指定的版本，应用 `patches/` 下的兼容修改，在 `out/kernel` 生成供宿主集成用的 ARM64 动态库。SDK 从 DEVECO_HOME 和 DEVECO_SDK_HOME 读取。

仓库只保存本项目源码、补丁和去标识的实验记录。签名材料、生成的 build-profile.json5、上游工作副本、参考项目、日志、固件和编译目录不纳入版本控制。上游的名称和图标约束见 [TRADEMARKS.md](https://github.com/tiann/iDroid/blob/main/TRADEMARKS.md)。

## P1 · 原生手机测试

目前可以在鸿蒙手机上运行原生检查。这台手机关闭了 AbilityKit 的 Native Child Process 接口，标准 POSIX `fork()` 的写时复制和共享页测试通过。上游预设的 92 GiB 连续区间与宿主有冲突，收窄至 68 GiB 后，连续预留和样本装载通过。[真机记录](docs/phone.md) 列出了各项结果。尚未启动 iOS。

1. 运行 `./scripts/prepare.ps1` 生成本地工程配置。使用已有的 DevEco Studio 或 DevEco CLI 为本工程配置手机调试签名。
2. 运行 `./scripts/build.ps1`，自动检查包类型、ARM64 库、子进程导出入口和依赖。没有签名配置时可生成未签名包进行离线检查。
3. 运行 `./scripts/test-phone.ps1 -Target '<手机 HDC 标识>'`。脚本校验设备必须为 phone，覆盖安装本项目的调试包、重启本应用并检查本轮日志。可将标识保存到本地 `out/phone.local` 以省略参数。最新报告写入 `out/logs/phone.txt`。调试窗口在前台时保持亮屏，离开窗口后由系统管理息屏。

## P2 · 分段装载和时间服务

使用 DevEco 自带的 Clang 和 ld64.lld 将 [自编样本](tests/fixture.c) 编译成小型 iOS ARM64 Mach-O。它作为只读数据随 HAP 打包。检查包括同时预留五个地址区间、装载段数据、冲突保护、零填充和直接调用 iDroid 的 BSD、Mach 时间服务。P2.1 还用显式构造的 ARM64 寄存器帧测试了上游分发器及错误进位。测试不会执行 Mach-O 文件或安装系统调用过滤器。

`./scripts/test-phone.ps1 -Runs 5 -WarmRuns 5` 连续冷启动五次，再在同一进程内点击本应用的“重新检测”五次。脚本只在本应用窗口位于前台且进程保持不变时点击。每轮都校验本次完整记录。默认检查当前手机路线，原版 AbilityKit 错误 16010004 和 92 GiB 地址冲突 EEXIST 保留为对照，仍写入报告。添加 `-RequireOriginal` 会同时要求这两个原版条件及报告回传成功。使用保留的调试包时加 `-HapPath ./out/OrchardLab-debug.hap`。

P2.2 使用 1 GiB 分块评估可用虚拟地址，用上游分配器实测普通区和堆区。P2.3 将连续地址范围改成 [4, 72) GiB，验证共享页保留、样本装载、寄存器分发、32 GiB 虚拟分配及回收。保留原范围作为对照，默认的严格检测仍会报告冲突。

P2.4 分别面向 iOS 和鸿蒙编译同一函数，比较完整机器码，在已签名的鸿蒙函数中检查 BSD 和 Mach 的返回数据。P2.5 使用上游加载器的参数布局函数构造启动栈，并验证输入越界时不写内存。

## P3 · ARM64 服务直接分发

参考平行窗的服务分发方式，独立实现[自编调用样本](tests/service.S)与[鸿蒙回调](entry/src/main/cpp/direct.cpp)。从 ARM64 寄存器接收调用号、参数和标志，直接进入 iDroid 的分发器。当前只允许两个时间服务，测试程序只调用签名 HAP 中的本地函数。

P3.1 和 P3.2 通过 POSIX `fork()` 验证写时复制、共享页和两个并存的工作进程。工作进程在同一虚拟地址拥有各自的私有状态，通过本地套接字将受限请求交给宿主。还覆盖了一个工作进程提前退出的情形。

## P4 · 共享内存与进程通信

使用 iDroid 的共享内存分配器传递调用和返回数据，套接字只通知读写轮次。确认旧内容在内存重新分配时清零，每轮结束后释放共享映射。

P4.1 在宿主内创建一个 Mach 任务，为两个工作进程分别分配回复端口。服务结果经过上游消息队列，再经共享内存送回调用方。测试核对每条消息的内容与归属，并验证端口销毁后的错误返回。

P4.2 为两个工作进程各建一个上游 Mach 任务。宿主使用跨任务发送权投递回复，验证同号端口隔离、接收缓冲区不足时重新读取和任务提前退出时的清理。

## P5 · 执行自编 iOS ARM64 入口

[独立程序](tests/guest.c) 只面向 iOS 编译。把自编 Mach-O 的完整代码段静态链接进待签名的 HAP。手机核对 `LC_MAIN`、装载数据和指令后，在两个工作进程中以 iDroid 的启动参数调用签名函数。只运行工程内置的样本，未加载系统固件、动态链接器或 IPA。

P5.1 允许样本直接调用两个时间函数。由[自编适配层](tests/guest-api.S)和工作进程将请求转给 iDroid。构建时核对目标文件只引用这两个函数，检查链接结果没有遗留重定位项。

P5.2 改用[工程自有库的接口声明](tests/OrchardTime.tbd)生成带动态导入的 Mach-O。手机读取符号表和间接符号表，在[白名单](entry/src/main/cpp/imports.cpp)内确定调用顺序。HAP 中的原生适配函数按这个顺序转交请求。

P5.3 打开手机上的“果园实验室”，在两处输入框填写 0 到 9999 的整数，点击“运行样本”。两个工作进程使用相反的参数顺序运行同一个 iOS ARM64 入口。结果一致才显示数值。点击“展开检测明细”可以查看各项结果及原版路线的两项对照。

## P6 · 从 iOS 样本传回图像

新增工程自有的帧缓冲区接口。工作进程中的 iOS 目标代码把数字绘制在 272 × 96 的 BGRA 共享内存中。宿主检查边界、像素颜色、笔画和像素总数。交互模式还要求两个工作进程交付完全相同的图像。

研究代码采用 GPL-3.0-or-later。项目不附带 Apple 软件。
