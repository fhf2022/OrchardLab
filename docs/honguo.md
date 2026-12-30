# 鸿果与 iDroid 的鸿蒙移植对照

本次逐个检查了 [鸿果 998bb77](https://github.com/hackeris/honguo/tree/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports) 中的 85 个 `.patch` 文件。其中 64 个属于 iDroid 主序列，4 个修改独立图形工程，12 个修改 Darling，5 个修改早期 Sandbox。按对应文件区分，不能把后 21 个也传给 iDroid 的 git apply。

## 版本选择与验证

| 鸿果版本 | iDroid 版本 | 按顺序应用成功 | 成功应用部分的 Git 树 |
| --- | --- | ---: | --- |
| c92ffed | a749a5a | 61 / 61 | `3978faded2396a73f179c67cb9dda8f8d91e9856` |
| 998bb77 | a749a5a | 64 / 64 | `8bc8944f4f0111659f441564720927c972c8ff25` |
| c92ffed | 0aeaf78 | 56 / 61 | `cd3278b8a62c4efe6f9bec18fe026d1a521a336d` |
| 998bb77 | 0aeaf78 | 58 / 64 | `ef8ee974919e0a3877ddb7735e5cf49b03af07cf` |

每个基线从独立的临时 Git 索引开始，用 `git read-tree HEAD` 加载原树。依照 [series](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/series) 顺序对每个补丁执行 `git apply --cached --whitespace=error`。失败的补丁整份跳过，继续记录后续结果。旧基线的数值只衡量能干净应用的数量，未将跳过补丁后的混合树作为可运行版本。序号 49、51、56、59、61 在旧树上出现冲突，新增的 64 也冲突。涉及 bsd_fs、fileport、proc、bsd 和 mach 的上下文，后续冲突可能受前一份失败影响。

原生构建使用 [鸿果指定的 iDroid 提交](https://github.com/tiann/iDroid/tree/a749a5a11c5b209576969e65f9df2eae7563145c)。[准备脚本](../scripts/prepare-native.ps1) 核验原始版本、完整补丁树和本项目的增量。[诊断工程](../scripts/prepare.ps1) 保留原来的 0aeaf78 版本，仅用于独立诊断和样本回归。构建原生内核时不叠加旧树的八个诊断补丁。

## 手机上的取舍

- **保留上游调用链**。HAP 通过本地套接字连接鸿果 supervisor，由新进程调用原有 `honguo_ikernel_main`。Mach、BSD、进程、调度、文件系统、Mach-O、dyld 和共享缓存都由同一套 iDroid 内核负责。手写解释器不参与系统启动。
- **区分两个限制**。该 PLR-AL30 的 AbilityKit 调用返回 16010004，服务查询返回 false。应用沙箱中的 POSIX fork 实测可用。另一个独立问题是继承地址空间中 75 GiB 处有宿主映射。原默认 4–96 GiB 预留返回 EEXIST，手机改为 4–72 GiB，保留低地址、共享区、堆和 commpage。没有覆盖已占用地址。这个上限只在此设备和构建上验证过。
- **区分手机与 Mac 身份**。采用 [原始缓存增量](../patches/native-ios-cache.patch) 复用缓存分页、重定位、原生线程位置索引和缺索引回退。保留 iPhone 的设备树、系统路径和 iOS 身份判断。禁止用全局替换 `identity::mac()` 的方式启用 Mac 专属服务。
- **准备系统卷**。沿用 [安装器](../native/installer/phone.go)、[原版固件流程增量](../patches/fwprep-ios.patch) 和鸿果的链接、TLS 适配。真实文件根与 supervisor 的临时测试目录分离。安装过程中需要格式化的仅是应用私有目录的稀疏文件。文件经来宾虚拟设备访问，使用原版 `newfs_apfs` 并检查 APFS 容器标识。发布完整目录前保留精简测试环境。
- **区分源码和实测**。下表的“直用”表示源码可直接随该版本集成，“移植”表示保留算法并改变条件或接线。“限定”表示依赖设备、程序类型或专用工作进程。“图形”和“诊断”分别表示独立的图形路径和观测设施。编译通过、整组启动通过，不等同于每个补丁的特定分支都已执行。

## iDroid 主序列

| 序号 | 补丁 | 主要改动文件 | 处理 | 评估 |
| ---: | --- | --- | --- | --- |
| 1 | [embed-ikernel](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/embed-ikernel.patch) | `CMakeLists.txt` | 直用 | 将 ikernel 编成对象目标，链接进 HAP 自带的原生库，保留程序入口和内核源码。 |
| 2 | [ohos-headers](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-headers.patch) | `bsd.cpp`、`bsd_net.cpp`、`isa_compat.cpp` 等 | 直用 | 收敛鸿蒙头文件和信号上下文差异，避免在 OHOS libc 下重复定义 AArch64 记录。 |
| 3 | [darwin-rusage](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/darwin-rusage.patch) | `darwin.cpp`、`darwin.h` | 直用 | 按 Darwin 的 144 字节布局写 rusage，处理最大驻留内存单位。 |
| 4 | [iokit-dict-entry](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/iokit-dict-entry.patch) | `iokit.cpp` | 直用 | 调整 IOKit 字典项构造，兼容鸿蒙 SDK 的 Clang。 |
| 5 | [ohos-code-pages](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-code-pages.patch) | `loader.cpp` | 直用 | 为 Mach-O 和共享缓存接入鸿蒙代码页映射，沿用原 loader 的文件边界检查。 |
| 6 | [ohos-native-pauth](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-native-pauth.patch) | `signals.cpp` | 直用 | 在鸿蒙信号路径保留硬件指针认证，未启用无 PAC 的替代路径。 |
| 7 | [fwprep-native-cache](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/fwprep-native-cache.patch) | `install.go` | 移植 | 上游只为 Mac 提供原始缓存选项。新增独立 iPhone 开关，禁止跨设备混用。 |
| 8 | [macos-cache-relocations](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/macos-cache-relocations.patch) | `loader.cpp` | 移植 | 将可写映射的原始 slide 记录交给鸿果重定位实现，扩展到 iPhone，并保留 Mac 分支。 |
| 9 | [macos-native-tls](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/macos-native-tls.patch) | `loader.cpp` | 移植 | 识别原版线程寄存器读取，手机和 Mac 沿用同一线程语义转换。 |
| 10 | [macos-allocator-range](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/macos-allocator-range.patch) | `vm.cpp`、`vm.h` | 限定 | Mac 分配器的高地址预留。手机只收窄默认预留区的上界，不使用 Mac 地址布局。 |
| 11 | [macos-pthread](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/macos-pthread.patch) | `bsd.cpp` | 限定 | Mac 分支处理 libpthread 注册的签名函数指针。手机先保留 iDroid 的 iOS 线程注册。 |
| 12 | [macos-demand-text](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/macos-demand-text.patch) | `loader.cpp`、`signals.cpp`、`vm.cpp` | 移植 | 沿用文本按需映射，iPhone 原始缓存走同一页跟踪入口。 |
| 13 | [macos-native-tsd-index](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/macos-native-tsd-index.patch) | `loader.cpp`、`cache.go`、`install.go` | 移植 | 安装时为每个映射生成 TSD 位置索引，保留磁盘原始字节。无索引时走源码的扫描路径。 |
| 14 | [macos-cache-image](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/macos-cache-image.patch) | `fileport.cpp`、`loader.cpp`、`main.cpp` | 移植 | 接入缓存模板、映射复用和描述符识别。将启用条件扩到 iPhone 的首进程。 |
| 15 | [musl-event-only](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/musl-event-only.patch) | `bsd.cpp`、`darwin.cpp`、`darwin.h` | 直用 | 处理 musl 的 O_SEARCH 与只监听 vnode 事件的文件描述符，避免误判读写模式。 |
| 16 | [ohos-thread-exit](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-thread-exit.patch) | `signals.cpp`、`threads.cpp` | 直用 | 按鸿蒙线程退出约定结束宿主线程，清理线程记录。 |
| 17 | [fwprep-guest-links](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/fwprep-guest-links.patch) | `data.go`、`image.go`、`install.go` 等 | 直用 | 固件提取和数据卷准备通过可替换的链接接口保存目标。 |
| 18 | [ohos-guest-links](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-guest-links.patch) | `CMakeLists.txt`、`bsd.cpp`、`bsd_fd.cpp` 等 | 直用 | 文件、目录和读链接操作识别扩展属性表示的客体链接。需配合 ohos/links.cmake。 |
| 19 | [ohos-signal-tls](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-signal-tls.patch) | `entry.S`、`loader.cpp` | 直用 | 信号到达鸿蒙回调前仍保留宿主 TLS。与 Go 安装器的 TLS 适配分开处理。 |
| 20 | [ohos-guest-call](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-guest-call.patch) | `loader.cpp`、`loader.h`、`signals.cpp` | 直用 | 用鸿果定义的来宾调用入口分发原生系统调用，保留内核的 Mach 与 BSD 实现。 |
| 21 | [macos-allocator-fallback](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/macos-allocator-fallback.patch) | `CMakeLists.txt`、`loader.cpp` | 限定 | 只有 Mac 身份且高地址不足时才使用 Mac 分配器的后备方案。 |
| 22 | [ohos-dylib-code](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-dylib-code.patch) | `bsd.cpp` | 直用 | 动态加载的库沿用鸿果私有代码页映射逻辑。 |
| 23 | [fwprep-launch-paths](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/fwprep-launch-paths.patch) | `macos.go` | 限定 | Mac 离线启动服务筛选按来宾链接查找程序。手机沿用原版 iOS 服务准备流程。 |
| 24 | [ohos-gpu-host](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-gpu-host.patch) | `gpu-host.cpp` | 图形 | 为独立 GPU 宿主接入系统 Vulkan 及面板输出，当前内核库不会自动启动该宿主。 |
| 25 | [fwprep-guest-assets](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/fwprep-guest-assets.patch) | `with-apfs.sh` | 限定 | 构建脚本允许复制嵌入式客体工具集。guest.lock 对应多平台归档，鸿果的 guest.py 只挑选 Mac 文件，手机须另按 iOS 清单选择。 |
| 26 | [ohos-gpu-region-fd](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-gpu-region-fd.patch) | `gpu-host.cpp` | 图形 | 为 GPU 共享区取得可独立持有的文件描述符，需对应的设备接口。 |
| 27 | [ohos-share-hot-cache](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-share-hot-cache.patch) | `vm.cpp` | 直用 | fork 前预热共享缓存的热文本，减少重复工作。 |
| 28 | [ohos-lazy-thread-reads](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-lazy-thread-reads.patch) | `loader.cpp` | 移植 | 只延迟冷文本的线程寄存器读转换，手机无索引扫描也交给相同页面调度器。 |
| 29 | [ohos-loader-footprint](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-loader-footprint.patch) | `loader.cpp`、`main.cpp` | 诊断 | 记录加载、重定位和缓存模板阶段的内存占用。 |
| 30 | [ohos-index-first](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-index-first.patch) | `loader.cpp` | 直用 | 完整且校验通过的索引可避免逐镜像遍历，索引缺失时需要回退。 |
| 31 | [ohos-cache-index-window](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-cache-index-window.patch) | `loader.cpp` | 直用 | 按窗口映射索引和原文件，用设备号与 inode 校验输入身份。 |
| 32 | [ohos-cache-source-release](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-cache-source-release.patch) | `loader.cpp` | 直用 | 模板构建完成后回收已无须保留的源文件页。 |
| 33 | [ohos-release-index-reads](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-release-index-reads.patch) | `loader.cpp` | 直用 | 减少索引读取时的预读，并在检查后释放临时映射。 |
| 34 | [ohos-cache-metadata](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-cache-metadata.patch) | `loader.cpp` | 直用 | 只读缓存元数据交给专用读取路径，独立于可写数据的重定位。 |
| 35 | [arm64-signal-record-bytes](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/arm64-signal-record-bytes.patch) | `isa_compat.cpp`、`signals.cpp` | 直用 | 按字节而非结构元素长度遍历 AArch64 信号扩展记录。 |
| 36 | [ohos-cache-data-usage](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-cache-data-usage.patch) | `bsd.cpp`、`signals.cpp`、`vm.cpp` | 诊断 | 跟踪缓存数据页使用和权限变化，受调试宏控制。 |
| 37 | [ohos-cache-pager](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-cache-pager.patch) | `bsd.cpp`、`loader.cpp`、`signals.cpp` 等 | 移植 | 通过原版页异常处理器按需装入缓存数据。手机改变启用条件，保持缺页处理器本身。 |
| 38 | [ohos-fileport-relay](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-fileport-relay.patch) | `fileport.cpp` | 直用 | 跨进程传递文件端口时使用受控中继，维持 iDroid 的文件描述符语义。 |
| 39 | [ohos-session-ui](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-session-ui.patch) | `proc.cpp` | 限定 | Mac 前台组件的内存压力优先级策略不直接套到 SpringBoard。 |
| 40 | [ohos-service-profile](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-service-profile.patch) | `macos.go` | 限定 | Mac 离线任务筛选支持宿主扩展服务配置版本，iOS 沿用自己的服务清单。 |
| 41 | [ohos-gpu-queue-sample](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-gpu-queue-sample.patch) | `gpu-host.cpp` | 图形 | 将 GPU 主机队列样本与来宾调用关联，不能作为画面已生成的证据。 |
| 42 | [ohos-panel-rows](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-panel-rows.patch) | `hostlink.cpp` | 图形 | 面板输出可协商按行更新，需客户端握手。没有协商时保留原协议。 |
| 43 | [ohos-application-link-flags](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-application-link-flags.patch) | `darwin.cpp` | 直用 | 保留虚拟链接的 BSD 标志和绑定文件身份，防止把链接目标当成链接本身。 |
| 44 | [ohos-session-timing](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-session-timing.patch) | `proc.cpp` | 诊断 | 记录进程进入 dyld 的时间，屏幕可用时间要另外测量。 |
| 45 | [ohos-exec-tables](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-exec-tables.patch) | `proc.cpp` | 诊断 | 记录 exec 前后页表占用与各加载阶段耗时。 |
| 46 | [ohos-gpu-control-header](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-gpu-control-header.patch) | `gpu-host.cpp` | 图形 | 校验 GPU 控制环上一次发布的头信息，依赖对应的宿主协议。 |
| 47 | [ohos-gpu-region-position](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-gpu-region-position.patch) | `gpu-host.cpp` | 图形 | 共享区描述符经 SCM_RIGHTS 传递时处理共享文件偏移。 |
| 48 | [ohos-gpu-region-private](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-gpu-region-private.patch) | `bsd.cpp`、`bsd_proc.cpp`、`gpu.cpp` 等 | 直用 | 保护 GPU 宿主文件描述符，不允许来宾按普通文件操作私有区域。 |
| 49 | [ohos-macos-terminal](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-macos-terminal.patch) | `bsd.cpp`、`bsd_fs.cpp`、`fileport.cpp` 等 | 限定 | Mac 终端、登录与 shell 生命周期，以及相关文件端口适配。iOS 不启动 Mac 的登录链。 |
| 50 | [ohos-signal-actions](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-signal-actions.patch) | `signals.cpp` | 直用 | 按 XNU 信号接口区分处理跳板与回调指针，保留调用方所需的认证语义。 |
| 51 | [ohos-runtime-fd](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-runtime-fd.patch) | `bsd.cpp`、`fileport.cpp`、`proc.cpp` | 直用 | 跟踪运行时文件描述符，避免来宾 close、dup 或 exec 误用宿主私有资源。 |
| 52 | [ohos-cache-exec](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-cache-exec.patch) | `bsd.cpp`、`loader.cpp`、`loader.h` 等 | 直用 | 在 workq_open 等单线程时机回收初始化后的冷映射。 |
| 53 | [ohos-mac-input](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-mac-input.patch) | `mac-input.c` | 限定 | 适配 mac-input 的 CoreFoundation 回调和 Mac 输入源，不能当作 iOS 触摸输入。 |
| 54 | [ohos-panel-peer](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-panel-peer.patch) | `bsd_net.cpp` | 图形 | 允许经核验的宿主面板端点参与本地通信，来宾 PID 与宿主 PID 分开识别。 |
| 55 | [ohos-startup-linkedit](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-startup-linkedit.patch) | `loader.cpp` | 直用 | 记录只读 LINKEDIT 的来源和范围，为启动后的延迟读取做准备。 |
| 56 | [ohos-late-cache](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-late-cache.patch) | `bsd.cpp`、`fileport.cpp`、`loader.cpp` 等 | 直用 | 固定缓存来源描述符并在较晚阶段回收冷数据，避免反复打开运行时描述符。 |
| 57 | [ohos-mach-waits](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-mach-waits.patch) | `ipc.cpp`、`log.cpp`、`log.h` 等 | 诊断 | 记录 Mach 端口等待与收发耗时，对启动持续无进展的情况定位有用。 |
| 58 | [ohos-mac-apps](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-mac-apps.patch) | `macapps.go` | 限定 | 为 Mac 应用安装和目录查找提供宿主回调。iOS 安装由自己的注册与容器流程负责。 |
| 59 | [ohos-disk-image](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-disk-image.patch) | `diskimage.cpp`、`proc.cpp`、`hfs.go` | 限定 | 将 Mac 磁盘附加操作委托给工作进程。iOS 首次格式化走 data.go 的虚拟卷流程，两者入口不同。 |
| 60 | [ohos-mach-pending](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-mach-pending.patch) | `ipc.cpp`、`ipc.h`、`mach.cpp` 等 | 诊断 | 跟踪每线程尚未完成的 Mach 接收、对端和消息标识。 |
| 61 | [ohos-cache-profile](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-cache-profile.patch) | `mach.cpp`、`proc.cpp`、`signals.cpp` | 诊断 | 按启动和进程阶段统计缓存使用，和真实内存、页表指标交叉核对。 |
| 62 | [ohos-mach-queue](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-mach-queue.patch) | `ipc.cpp`、`shm.cpp`、`shm.h` | 直用 | 在共享锁恢复后检查 Mach 消息队列的一致性。源于平板上 launchd 的故障，手机尚未单独触发该故障。 |
| 63 | [ohos-resolve4](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-resolve4.patch) | `bsd_net.cpp` | 直用 | 提供鸿蒙 IPv4 解析路径，保留客体 mDNSResponder 与 idroid-dns 的分工。需要对应来宾工具。 |
| 64 | [ohos-socket-flags](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/patches/ohos-socket-flags.patch) | `bsd.cpp`、`bsd_net.cpp` | 直用 | 维护套接字关断及标志的来宾语义，涉及本地数据报与写方向关闭。 |

## 另行编译的图形依赖

序号沿用本次文件清单，以便追溯。这里四项需要各自的 Rust 上游和版本锁。仅编译 ikernel 或通过样本绘制测试不能证明系统桌面已显示。

| 序号 | 补丁 | 主要改动文件 | 处理 | 评估 |
| ---: | --- | --- | --- | --- |
| 77 | [ohos-private-pool](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/gpu/patches/metal2vulkan/ohos-private-pool.patch) | `memory.rs` | 图形 | Metal2Vulkan 将私有对象分配集中到内存池，需同版 Rust 运行库。 |
| 78 | [ohos-shader-int64](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/gpu/patches/metal2vulkan/ohos-shader-int64.patch) | `floor.rs`、`own.rs`、`pipeline.rs` 等 | 图形 | 在 Vulkan 设备不启用 shaderInt64 时约束可提交的着色器模块，需配套编译路径。 |
| 79 | [ohos-headless](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/gpu/patches/reims-vgpu/ohos-headless.patch) | `linux.rs`、`Cargo.toml`、`build.rs` 等 | 图形 | reims-vgpu 使用无桌面依赖的鸿蒙后端，涉及 Cargo 和构建脚本。 |
| 80 | [ohos-region-fd](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/gpu/patches/reims-vgpu/ohos-region-fd.patch) | `graphics.rs`、`vm.rs` | 图形 | 为 reims-vgpu C 接口提供具有独立所有权的共享区文件描述符。 |

## Darling 与旧 Sandbox

这些补丁分别针对 Darwin 兼容层的另一套 RPC 和自有沙箱。当前的来宾任务、内存和 IPC 已由 iDroid 负责，未将这些文件引入产品构建。

| 序号 | 补丁 | 主要改动文件 | 处理 | 评估 |
| ---: | --- | --- | --- | --- |
| 65 | [darlingserver-bootstrap-inline](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/darlingserver-bootstrap-inline.patch) | `rpc-supplement.h`、`message.hpp`、`generate-rpc-wrappers.py` 等 | 旧路线 | 把 Darling 进程启动所需的参数内联到 RPC，依赖 darlingserver。 |
| 66 | [darlingserver-microthread-migration](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/darlingserver-microthread-migration.patch) | `thread.hpp`、`thread.cpp` | 旧路线 | 固定微线程迁移时的状态，服务于 Darling 的线程调度。 |
| 67 | [darlingserver-s2c-memory](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/darlingserver-s2c-memory.patch) | `rpc-supplement.h`、`process.hpp`、`thread.hpp` 等 | 旧路线 | 服务端使用 S2C 通道完成受控内存传输，依赖等待中的 RPC。 |
| 68 | [darlingserver-vchroot-path-inline](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/darlingserver-vchroot-path-inline.patch) | `generate-rpc-wrappers.py`、`call.cpp` | 旧路线 | 虚拟根目录路径随 RPC 传递，与 mldr 配对。 |
| 69 | [launcher-shellspawn-socket](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/launcher-shellspawn-socket.patch) | `darling.c` | 旧路线 | 处理嵌入式 Sandbox 下的 shellspawn 套接字路径。 |
| 70 | [libkqueue-acceptconn](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/libkqueue-acceptconn.patch) | `platform.c` | 旧路线 | 适配 libkqueue 对监听描述符的识别。 |
| 71 | [mldr-bootstrap-inline](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/mldr-bootstrap-inline.patch) | `mldr.c` | 旧路线 | mldr 在启动消息中传递参数，与服务端内联补丁配对。 |
| 72 | [mldr-main-stack](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/mldr-main-stack.patch) | `mldr.c` | 旧路线 | 提前预留 mldr 主栈，解决对应宿主布局问题。 |
| 73 | [mldr-s2c-memory](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/mldr-s2c-memory.patch) | `elfcalls.h`、`elfcalls.c` | 旧路线 | 为 mldr 添加 S2C 内存调用接口。 |
| 74 | [mldr-vchroot-path-inline](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/mldr-vchroot-path-inline.patch) | `mldr.c` | 旧路线 | mldr 侧内联虚拟根目录路径。 |
| 75 | [xnu-bootstrap-inline](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/xnu-bootstrap-inline.patch) | `vchroot_userspace.c`、`for-sysconfig.c`、`csrctl.c` 等 | 旧路线 | Darling 的 XNU 兼容库配合启动参数内联。 |
| 76 | [xnu-s2c-memory](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/darling/xnu-s2c-memory.patch) | `dserver-rpc-defs.h`、`elfcalls_wrapper.c`、`dserver-rpc-defs.c` 等 | 旧路线 | Darling 的 XNU 兼容库配合暂存描述符与 S2C 传输。 |

| 序号 | 补丁 | 主要改动文件 | 处理 | 评估 |
| ---: | --- | --- | --- | --- |
| 81 | [darling-macho-compat](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/sandbox/darling-macho-compat.patch) | `vfs_mm.c` | 旧路线 | Sandbox 自有 VFS 对 Mach-O 文件映射做兼容处理。现用内核自带 Mach-O 加载器。 |
| 82 | [darling-proc-compat](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/sandbox/darling-proc-compat.patch) | `filesystem.md`、`sandbox_profile.h`、`tests_proc_roster.c` 等 | 旧路线 | 适配该 Sandbox 的 proc 可见性、链接解析和描述符记账。 |
| 83 | [darling-socket-compat](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/sandbox/darling-socket-compat.patch) | `tests_vfs_socket.c`、`vfs_fd_create.c`、`vfs_socket.c` 等 | 旧路线 | 适配该 Sandbox 的 Unix 域套接字路径及消息结构。 |
| 84 | [sandbox-clock-nanosleep](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/sandbox/sandbox-clock-nanosleep.patch) | `dispatcher_pid_resource.c`、`tests_dispatcher_collab_identity.c`、`unit_test_dispatcher_collab_identity.sh` | 旧路线 | 睡眠期间释放 Sandbox 引擎锁，避免阻塞并发调度。 |
| 85 | [sandbox-s2c-memory](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/sandbox/sandbox-s2c-memory.patch) | `dispatcher.c` | 旧路线 | 在 Sandbox 分派器中增加 Darling S2C 内存路径所需的操作。 |

## 补丁之外的依赖

- [OHOS 适配目录](https://github.com/hackeris/honguo/tree/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/ohos) 提供代码页、缓存重定位、TSD 窗口、分页、文件端口和元数据链接实现。仅复制补丁会缺少头文件或链接包装。
- [进程与会话目录](https://github.com/hackeris/honguo/tree/998bb77fae1959bb96870bdf267e7063dd0788de/app/entry/src/main/cpp/macos) 中的 child、supervisor、session 及内存压力监测一同接入。手机增加了 iOS 与首次格式化两种入口，保留对照样本。
- [安装器构建脚本](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/ports/idroid/build-installer.sh) 的 Go overlay 与 TLS 槽用于独立的 ARM64 安装器进程。编译器和模块缓存在项目 out 目录，未修改系统 Go 安装。
- [鸿果的平板验收记录](https://github.com/hackeris/honguo/blob/998bb77fae1959bb96870bdf267e7063dd0788de/app/docs/compatibility-validation.md) 涉及 SLG-W10、API 26、macOS。此次只测 PLR-AL30 手机和 iOS。对照样本在手机的地址预留失败不能外推为所有平板都能成功，本次没有在 GEM-W00 平板上运行同一套测试。
