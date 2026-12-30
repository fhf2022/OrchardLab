# 手机原生移植的技术选择

2026-12-30（北京时间）整理。结论限定于所列源码版本和[这台手机的签名 HAP 实测](phone.md)。

## 为什么 ARM64 能复用，又在哪一步受阻

[ParallelWin 的宿主](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/native/host/application.cpp#L78-L95) 用 ArkTS 显示界面，N-API 接入 C++，用 Native Child Process 启动独立会话。其 [构建文档](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/docs/build.md) 说明了 CMake 与 Zig 各自负责的组件，图形数据通过 NativeBuffer 提交。它移植的 [PocketNT](https://github.com/everettjf/PocketNT) 在 Android 上用用户态 NT 内核加载 ARM64 Windows 软件，系统服务由兼容层提供。x64 另需 Windows 自带的翻译组件。

[iDroid 的设计](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/docs/architecture.md) 同样利用宿主与客体共用 ARM64 指令集。它加载 Mach-O，C++20 的 ikernel 处理 BSD、Mach、IPC 等服务，Go 的 fwprep 负责固件准备。上游以宿主进程隔离不同 iOS 进程，并用共享内存维护跨进程对象。

这带来三个独立问题。

1. **指令和调用约定。** 同源小函数的 24 条指令逐字节一致，签名宿主能消费由上游服务写入的数据。真实应用还有动态链接、线程状态和 arm64e 等条件。
2. **地址布局。** 每个进程都希望在相同的虚拟地址找到自己的程序、栈及数据。本机已验证 [4, 72) GiB 可连续预留。两个线程仍共享同一地址空间，无法仅靠换线程隔离两个使用相同地址的程序。
3. **进程能力。** 这台手机上 `OH_Ability_IsNativeChildProcessSupported` 返回 false，实际启动返回 16010004。华为[原生子进程接口](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-references/capi-native-child-process-h/)与[进程模型](https://developer.huawei.com/consumer/cn/doc/harmonyOS-guides/process-model-overview/)说明了设备差异。另测的 POSIX `fork()` 可复制应用的进程，父子进程能交换共享页数据。这个接口没有提供 AbilityKit 的生命周期管理。

## 平行窗的哪些部分已经在手机上验证

平行窗的[设备清单](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/entry/src/main/module.json5#L6)列出平板和二合一设备。手机实验从这些实现里借鉴了服务分发、进程通信和提交画面的设计。实际的 iOS 服务由本项目适配的 iDroid 核心提供。

| 机制 | 平行窗 | OrchardLab 早期样本结果（P1 至 P13） |
| --- | --- | --- |
| 进程 | [通过 AbilityKit 创建原生子进程](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/native/host/application.cpp#L84-L95) | 该接口在本机关闭。使用 POSIX fork 和 waitpid 管理两个短时工作进程，映射到 iDroid 进程表。未验证长期后台运行 |
| 系统服务 | [选择可直接进入 NT 分发器的调用](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/patches/0042-native-arm64-service-dispatch.patch) | 用受限的已签名适配函数向 iDroid 传递寄存器帧，执行 BSD 时间、身份、标准输出和 Mach 时基服务 |
| 通信 | [本地套接字与共享数据](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/patches/0001-harmonyos.patch#L2956) | 套接字只发轮次通知。两个进程使用独立 Mach 任务、回复端口和共享内存槽位。一个进程退出后另一个还能完成请求 |
| 图形 | [NativeBuffer 和 NativeWindow](https://github.com/hackeris/ParallelWin/blob/a7711ff9b27ffa3bc89aa28766fc5b536a3d7389/native/host/display.cpp#L398-L477) | 自编 iOS 绘图库在 CPU 上生成图像，经 IOSurface、原生窗口提交到 ArkUI。没有验证 UIKit、Metal 或系统合成器 |

## 从签名样本到完整系统之间的差距

P13 可以执行上游未修改的 [hello.c](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/tests/guest/hello.c)。使用 iOS ARM64 目标编译原文件，采用工程自己的精简 printf 和系统服务接口。执行前从随包的 Mach-O 数据核对代码、导入、入口及只读字符串，实际调用 HAP 签名范围内的函数。应用不会把任意输入文件转换为可执行代码。

P14 至 P27 在手机上使用真实固件检查了 82 个缓存文件、707 个 launchd 导入和 dyld 的实际绑定结果。这些解释器测试保留为定位工具。它们能用确定的检查点缩小错误范围，但每个指令和每个模拟接口都要维护，无法代表长期运行的原生进程树。

P28 改用[鸿果的鸿蒙原生移植](honguo.md)和它锁定的 iDroid 提交。手机原生进程已执行真实的 launchd、fsck 和 mount。保留宿主进程的映射，其余地址由来宾内核管理。原版系统动态链接器和共享缓存能在实测区间内工作。精简配置已在同一台手机上启动 SpringBoard 并用触摸进入“设置 → 通用 → 关于本机”。桌面和触摸使用真实 iOS 显示服务与 CPU 合成。该结果不覆盖所有 arm64e ABI、Metal 加速或后台运行稳定性。

## 公开项目的证据范围

| 参考 | 仓库能支持的判断 |
| --- | --- |
| [鸿果](https://github.com/hackeris/honguo/tree/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid) | 使用 iDroid 执行 macOS，有 SLG-W10 平板的验收记录。工程直接接入该版本的 64 个补丁、进程管理、安装器适配和面板。 |
| [vrmaurice/idroid-harmonyos](https://github.com/vrmaurice/idroid-harmonyos/blob/ee58e35a09f089926aec0085e8a3357d52b03058/README.zh-CN.md) | 作者报告在手机上启动，构建产物为 APK，依赖卓易通。此路线已排除。 |
| [StormDAmon/iDroid-ohos](https://github.com/StormDAmon/iDroid-ohos/blob/6dd8c278b21898575e035bd7aa7b62002ef5cbf4/docs/ohos-pc-local-findings.md) | 记录了鸿蒙 PC 上的系统能力测试，设备与应用进程模型不同。 |
| [SukairaDev/iDroid-HarmonyOS](https://github.com/SukairaDev/iDroid-HarmonyOS/tree/f38ce992765a9459744ba4e0208991e39054edd3) | 所查版本含 AndroidManifest 和 APK 构建脚本，未见手机原生 HAP 入口。 |
| [Mate Xs 2 移植](https://github.com/q86139-hub/idroid-Snapdragon888-HUAWEI-matexs2) | 针对保留 Android 运行环境的 HarmonyOS 4.2，与本次所用 HarmonyOS 7 手机不同。 |
| [HiSH](https://github.com/harmoninux/HiSH) 与 [Kernarium](https://github.com/imxieyi/Kernarium) | 提供另一种设计参考。宿主可以原生运行服务逻辑，用解释器执行客体用户态代码。这些项目运行 Linux，不能作为 iOS 启动的证据。 |

在上述可核对的公开材料中，尚未找到能复现 HarmonyOS 7 手机通过纯原生 HAP 启动完整 iOS 的实现。这个结论限于本次检索。

## 存储与源码管理

[OrchardLab](https://github.com/fhf2022/OrchardLab) 按 [GPL-3.0-or-later](../LICENSE) 开源。工程使用 `upstream.lock` 和补丁复现上游修改，避免重复提交整个上游仓库。应用使用独立名称、包名和图标，遵守[上游名称与图标约定](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/TRADEMARKS.md)。原生内核还依赖鸿果版本锁，具体许可沿用各上游文件声明。

24B156 的四个安装输入共 10,821,355,888 字节，保存在用户 Downloads 中。传输时手机上也要保存输入。系统卷与缓存解包后另占空间。已安装系统的手机使用 Cryptex 中现有的缓存，核对来源后可移除重复输入。本次从手机回收约 15.90 GiB，保留电脑上的四个安装组件。旧版精简环境的 84 个输入约 5.82 GiB，可以独立核对 SHA-256。稀疏磁盘的逻辑容量不等于实际占用。
