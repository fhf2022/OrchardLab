# 果园实验室 · OrchardLab

OrchardLab 把 [iDroid](https://github.com/tiann/iDroid) 的 iOS 用户态内核和[鸿果](https://github.com/hackeris/honguo)的鸿蒙原生适配移植到 HarmonyOS 手机。原生 HAP 通过 ArkTS、HarmonyOS Native SDK 和 C++20 运行 ARM64 程序。系统启动不依赖 Android 兼容容器。

[GPL-3.0-or-later](LICENSE) · [原生启动与补丁对照](docs/honguo.md) · [技术选择与参考项目](docs/port.md) · [手机验证记录](docs/phone.md)

## 真机进展

在 HarmonyOS 7 手机 PLR-AL30（API 26）上，签名调试 HAP 已从 iPhone14,7 的 iOS 27.2.1（24B156）系统卷进入 SpringBoard 主屏幕。原始 dyld 和 arm64e 共享缓存由 iDroid 加载。来宾 launchd 启动文件系统检查、挂载、SpringBoard 和 backboardd，解释器仅用于独立诊断。

| 模式 | 验证范围 |
| --- | --- |
| 精简 GPU | 系统壁纸、Dock、长按菜单、主屏翻页和设置。实测设备使用 Maleoon 920，来宾通过 Metal 和 Vulkan 合成 |
| 精简 CPU | 软件合成，进入设置、通用和关于本机。打开实用工具，用系统计算器完成 23 × 47 = 1,081 |
| 标准启动 | 已收到 780 × 1688 的系统首帧。后台服务频繁被回收，尚未通过桌面交互验收 |

目前为实验性移植。精简 GPU 模式由来宾绘制状态栏、壁纸、动画和玻璃背景。开机后第一次翻页可能卡顿，内存压力下应用和桌面都有重启的可能。依赖定位或账号的小组件可能只显示占位卡片。仓库提供源代码、补丁和构建脚本，固件和本机签名材料由使用者自行准备。

## 在手机上复现

Windows 主机需要 PowerShell 7、DevEco Studio 及其本地 SDK、Git 和 Python 3.9+。首次构建会联网获取固定版本的源码、依赖和 Go 1.26.12。全新检出默认从源码构建基础包，无需登录 GitHub 或使用 Mac。若本地已有 `out/tools/guest.zip`，默认核对其 SHA-256 后加入辅助程序。详见[构建选项与辅助程序](docs/build.md)。开发者证书和调试 profile 由使用者自行配置。

1. 执行 `./scripts/prepare.ps1`，在本地配置 DevEco 的手机调试签名。执行 `./scripts/build.ps1`，需要桌面 GPU 合成时，按[构建指南](docs/build.md#桌面-gpu-合成)准备带图形驱动的辅助归档，再运行 `./scripts/build.ps1 -WithGpu`。原生内核版本、鸿果版本、补丁顺序和应用后 Git 树在 `scripts/prepare-native.ps1` 中校验。
2. 执行 `./scripts/test-phone.ps1 -Target '<手机 HDC 标识>'`。脚本会检查机型类别、安装本项目的签名调试包并点击“运行诊断”。日常打开 HAP 直接显示启动页，无需等待诊断。如将目标标识保存在忽略跟踪的 `out/phone.local`，后续可以省略参数。
3. 执行 `python -B scripts/fetch-phone.py`。通过上游下载器解析苹果固件的 ZIP 目录，只在用户 Downloads 下的 `OrchardLab/members-24B156` 写入四个所需组件。已存在的不同文件会保留并报错。
4. 执行 `./scripts/sync-firmware.ps1 -Target '<手机 HDC 标识>'`。核对每个组件的 SHA-256。点“检查卷”验证设备树和 OS 卷首块，点“安装系统”运行原版 fwprep。第一次安装需要联网。HAP 声明 `INTERNET` 和 `GET_WIFI_INFO`，后者用于同步当前 Wi-Fi 的连接状态、信号和链路参数。安装期间请保留当前应用和 HDC 连接。
5. 在 PLR-AL30 上选择“精简 GPU”测试系统合成和视频解码，也可点“精简 CPU”使用软件合成。未打包 GPU 组件时仅提供软件合成。“标准启动”使用完整服务清单。各模式共用数据盘。看见苹果标志后等待主屏幕，向左滑到第二页可打开实用工具里的计算器。画面底部上滑返回。右上角的“停止”会结束本次会话并保留卷。
6. 已安装系统时，在应用前台运行 `./scripts/test-boot.ps1 -Target '<手机 HDC 标识>' -Lean -MinFrames 2` 交叉核对主窗口、SpringBoard 里程碑和原生帧记录。测试精简 GPU 时将 `-Lean` 改为 `-Gpu`。对已运行的会话改用 `-Observe`。仅在带辅助程序的构建中加 `-RequireStartup`，同时检查 SpringBoard 的启动完成通知。与 `-MinFrames 2` 合用时，还会等到出现桌面候选画面，再复查至少 12 秒并核对 SpringBoard 的进程身份。新启动中换过桌面进程会报错，恢复后的状态可用 `-Observe` 另查。仍需目视确认壁纸和图标。主屏第一页可用 `./scripts/test-desktop.ps1 -Target '<手机 HDC 标识>' -Pairs 2` 测量翻页。加 `-StopAfter` 时，脚本还会核对返回启动页及该应用 UID 下只余原宿主进程。

### 目录与诊断

- `out/native-src` 为固定版本的鸿果和 iDroid 工作副本。Go 编译器、模块、编译缓存和中间产物不进入 Git。日常构建不需要在系统上安装专用 Go 或 WSL。
- 手机上的 `orchard-runtime/24B156` 仅位于本应用的 files 目录。`firmware` 放输入，`.staging` 是安装器专用的未发布工作区，`system/root` 为已安装的系统目录。来宾磁盘是独立的稀疏文件，不映射宿主物理分区。
- 诊断和按需绑定优先使用安装卷的 Cryptex，安装卷损坏时直接报错。旧版 `root` 是可选的精简环境。`scripts/sync-runtime.ps1` 用于从已有提取目录同步 84 个诊断输入，不是完整安装的必选步骤。原版固件与开发日志不随项目发布。
- `-RequireRuntime` 检查诊断输入。`-RequireOriginal` 保留早期 AbilityKit 子进程及原始地址区间的严格对照，当前 PLR-AL30 在这两项不满足原始条件。原生 ARM64 样本单独校验退出码 42。调用原生系统入口时不运行解释器。

## 许可与上游

OrchardLab 的项目代码采用 [GNU 通用公共许可证第 3 版](LICENSE)或你选择的任何后续版本（`GPL-3.0-or-later`），与 [iDroid 的许可](https://github.com/tiann/iDroid#license)一致。代码按现状提供，不附带任何担保。第三方代码和素材保留各自的版权与许可。

- 原生内核来自 [iDroid a749a5a](https://github.com/tiann/iDroid/tree/a749a5a11c5b209576969e65f9df2eae7563145c)，鸿蒙适配来自[鸿果 998bb77](https://github.com/hackeris/honguo/tree/998bb77fae1959bb96870bdf267e7063dd0788de)。[版本校验脚本](scripts/prepare-native.ps1)按顺序重放 64 份移植补丁和本项目的[增量](patches)。诊断工程另由 [upstream.lock](upstream.lock) 固定版本。
- iDroid 的名称和图标受其[商标条款](https://github.com/tiann/iDroid/blob/main/TRADEMARKS.md)约束。OrchardLab 是独立移植，使用自己的名称、图标和应用标识。上游项目与设备厂商没有为本项目背书。
- 本许可证不授予 Apple 系统镜像、固件或其他第三方专有材料的分发权。

## 早期验证记录

以下各段记录对应阶段的历史结果。P0 到 P13 建立诊断工程和可交互样本。P14 到 P27 使用真实 dyld 和共享缓存逐项检查映射、重定位、绑定、线程启动和 libSystem 入口，详见[手机记录](docs/phone.md)。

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

P6.1 将结果区域接入鸿蒙 `XComponent`。原生宿主按缓冲区行宽提交样本绘制的图像。自动测试逐轮核对当前进程的窗口提交记录与界面返回值。

P6.2 使用上游 `iosurface` 实现分配、持有、加锁、解锁及释放。手机嵌入模式使用共享内存存放状态和像素，避免依赖来宾文件系统。只测试 CPU 绘制。

P6.3 按上游 surfaceport 用例的顺序释放创建者的引用，随后从 Mach 发送权复原画面。最后一份发送权释放后，旧端口和图像编号均不可用。

## P7 · 在同一进程组连续计算

每个工作进程连续运行 16 次入口，复用各自的 Mach 任务、回复端口和 IOSurface。父进程核对每帧后发送下一组参数。自动检测合计核对 32 帧和 64 次实际时间服务回复。交互页面仍按每次点击建立并回收进程组。

P7.1 检查编译器生成的带返回地址认证的嵌套函数。本机支持该指令序列，未变更设备指针认证设置。测试不覆盖完整 arm64e 动态链接。

## P8 · 客体进程身份

两个工作进程通过 iOS 样本导入的 `getpid()` 和 `getppid()` 读取各自的客体进程号和共同的父进程号。[宿主](entry/src/main/cpp/processes.cpp)负责关联鸿蒙进程、Mach 任务与上游进程表，处理退出和注销。连续计算阶段每帧包含两次时间服务和两次身份查询，32 帧共 128 次服务回复。

## P9 · 在来宾栈上执行入口

每个工作进程在自己的预留区域内生成 iDroid 启动参数，使用该栈运行自编 iOS 程序。进入服务时切回鸿蒙栈，返回后继续使用来宾栈。回调检查局部变量地址和栈对齐，保护页保持不可访问。

## P10 · 标准输出

样本通过 `write(1, ...)` 输出十进制结果和换行。宿主通过 iDroid 的 BSD 写入服务转交到各自的私有管道，读回后与返回值和实际像素交叉核对。只接受这个固定输出接口，全部数据留在内存。

## P11 · 两个 iOS 镜像

绘图函数拆分为[单独构建的 iOS 动态库](tests/draw.c)。手机读取主程序和库的 Mach-O 元数据，核对依赖关系、符号来源、导出地址及两段代码。跨镜像调用使用同一来宾栈。两个入口均在构建时链接到签名 HAP，只覆盖工程自己的固定镜像，尚不支持系统 dyld 或外部动态库。

## P12 · 运行 iDroid 上游 hello.c

直接编译上游的 [tests/guest/hello.c](https://github.com/tiann/iDroid/blob/0aeaf78132070154a90404559d60b801a3abaa22/tests/guest/hello.c)，源码未改。工程提供[最小头文件与 printf](tests/minilib/printf.c)，`getpid` 和 `write` 经上游 BSD 服务处理。手机检测两次独立启动的进程号、argc 和 argv[0]。上游输出里的 libSystem 是固定字符串，实测没有使用苹果系统库。

## P13 · 交互复验

点击“上游 hello.c”，输入 1 至 16 个英文字母、数字、短横线或下划线，再运行。名字只作为程序参数，界面显示进程实际写到管道的内容。切回加法页会恢复已验证的画面。

用 `./scripts/test-phone.ps1 -Runs 5 -WarmRuns 5 -ExerciseUI` 验证冷启动、同进程重测和两页交互。脚本会在每次点击和按键前确认当前前台窗口仍属于本应用。交互用例输入 987、65 和随机的四位程序名，核对实际提交的 1052 画面及两个程序路径，切换后再检查一遍。

研究代码采用 GPL-3.0-or-later。项目不附带 Apple 软件。
