# 手机原生移植的技术选择

2026-12-30（北京时间）整理。结论限定于所列源码版本和[这台手机的签名 HAP 实测](phone.md)。

## 为什么 ARM64 能复用，又在哪一步受阻

[ParallelWin 的宿主](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/native/host/application.cpp#L78-L95) 用 ArkTS 显示界面，N-API 接入 C++，用 Native Child Process 启动独立会话。其 [构建文档](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/docs/build.md) 说明了 CMake 与 Zig 各自负责的组件，图形数据通过 NativeBuffer 提交。它移植的 [PocketNT](https://github.com/everettjf/PocketNT) 在 Android 上用用户态 NT 内核加载 ARM64 Windows 软件，系统服务由兼容层提供。x64 另需 Windows 自带的翻译组件。

[iDroid 的设计](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/docs/architecture.md) 同样利用宿主与客体共用 ARM64 指令集。它加载 Mach-O，C++20 的 ikernel 处理 BSD、Mach、IPC 等服务，Go 的 fwprep 负责固件准备。上游以宿主进程隔离不同 iOS 进程，并用共享内存维护跨进程对象。

这带来三个独立问题。

1. **指令和调用约定。** 同源小函数的 24 条指令逐字节一致，签名宿主能消费由上游服务写入的数据。真实应用还有动态链接、线程状态和 arm64e 等条件。
2. **地址布局。** 每个进程都希望在相同的虚拟地址找到自己的程序、栈及数据。本机已验证 [4, 72) GiB 可连续预留。两个线程仍共享同一地址空间，无法仅靠换线程隔离两个使用相同地址的程序。
3. **进程能力。** 这台手机上 `OH_Ability_IsNativeChildProcessSupported` 返回 false，实际启动返回 16010004。华为[原生子进程接口](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/capi-native-child-process-h/)与[进程模型](https://developer.huawei.com/consumer/cn/doc/harmonyOS-guides/process-model-overview/)说明了设备差异。另测的 POSIX `fork()` 可复制应用的进程，父子进程能交换共享页数据。这个接口没有提供 AbilityKit 的生命周期管理。

## 公开项目的证据范围

| 参考 | 仓库能支持的判断 |
| --- | --- |
| [vrmaurice/idroid-harmonyos](https://github.com/vrmaurice/idroid-harmonyos/blob/ee58e35a09f089926aec0085e8a3357d52b03058/README.zh-CN.md) | 作者报告在手机上启动，构建产物为 APK，依赖卓易通。此路线已排除。 |
| [StormDAmon/iDroid-ohos](https://github.com/StormDAmon/iDroid-ohos/blob/6dd8c278b21898575e035bd7aa7b62002ef5cbf4/docs/ohos-pc-local-findings.md) | 记录了鸿蒙 PC 上的系统能力测试，设备与应用进程模型不同。 |
| [SukairaDev/iDroid-HarmonyOS](https://github.com/SukairaDev/iDroid-HarmonyOS/tree/f38ce992765a9459744ba4e0208991e39054edd3) | 所查版本含 AndroidManifest 和 APK 构建脚本，未见手机原生 HAP 入口。 |
| [Mate Xs 2 移植](https://github.com/q86139-hub/idroid-Snapdragon888-HUAWEI-matexs2) | 针对保留 Android 运行环境的 HarmonyOS 4.2，与本次所用 HarmonyOS 7 手机不同。 |
| [HiSH](https://github.com/harmoninux/HiSH) 与 [Kernarium](https://github.com/imxieyi/Kernarium) | 提供另一种设计参考。宿主可以原生运行服务逻辑，用解释器执行客体用户态代码。这些项目运行 Linux，不能作为 iOS 启动的证据。 |

在上述可核对的公开材料中，尚未找到能复现 HarmonyOS 7 手机通过纯原生 HAP 启动完整 iOS 的实现。这个结论限于本次检索。

## 存储与源码管理

保留独立私有仓库，使用 `upstream.lock` 和补丁复现上游修改，避免重复提交整个上游仓库。应用使用独立名称、包名和图标，遵守[上游名称与图标约定](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/TRADEMARKS.md)。公开参考项目未作为产品依赖。

当前手机实验只带自编样本。完整固件阶段另计，[上游的 iOS 表格](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/README.md#supported-systems) 给出的量级为下载 11 GB、设备可用存储 50 GB。本阶段没有下载固件，也不需要在电脑上预留同等空间。
