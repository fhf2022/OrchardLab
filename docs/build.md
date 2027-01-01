# 构建选项与辅助程序

先按 [README](../README.md#在手机上复现) 准备 DevEco 和调试签名。在仓库根目录用 PowerShell 7 选择下列一种方式构建。各构建共用原生 ARM64 内核和 fwprep。CPU 版可以只使用源码。GPU 版需要带图形驱动的 iDroid 辅助归档。

| 命令 | 辅助程序来源 |
| --- | --- |
| `./scripts/build.ps1` | 默认模式。在本地找到 `out/tools/guest.zip` 就按鸿果锁定的摘要校验并使用，校验失败会终止。没有该文件时构建基础包 |
| `./scripts/build.ps1 -GuestMode Core` | 强制构建基础包，忽略已有归档 |
| `./scripts/build.ps1 -GuestMode Upstream` | 优先使用同一份已校验归档。缺少时通过已登录 GitHub 的 `gh` 获取固定的 iDroid Actions 归档。归档有保留期限，过期后请用基础包或自行编译 |
| `./scripts/build.ps1 -LocalGuestSha256 '<64 位十六进制摘要>'` | 仅使用下文的 `out/tools/guest-local.zip`，每次都要显式传入摘要 |

基础包不附带 iDroid 的安装辅助程序、DNS 辅助程序和音频驱动。已在手机已有系统卷上验证主屏幕和设置。带辅助程序时，精简和标准模式都注册 `idroid-installd` 与 `idroid-dns`。前者接收 SpringBoard 启动完成通知。程序是否被打包不能证明应用安装、网络或音频功能正常。

已安装系统后，保持 HAP 启动页在前台。基础包可运行以下检查。带辅助程序的包可再加 `-RequireStartup`。脚本只检查指定里程碑，主屏幕内容和点按需另外核对。

```powershell
./scripts/test-boot.ps1 -Target '<手机 HDC 标识>' -Lean -MinFrames 2 -StopAfter
```

## 桌面 GPU 合成

在有辅助归档的构建命令上加 `-WithGpu` 可打包鸿果的 OHOS 图形组件。这个选项和 `-GuestMode Core` 不能同时使用。首次运行会准备 Rust 工具链并编译，后续构建会校验并复用本地缓存。原生 HAP 使用系统 Vulkan 加载器，来宾的 Reims 图形驱动和宿主库都使用 Wire 3。

`scripts/build-status.py` 用 Native SDK 的 Clang、Rust 工具链的链接器和 [apple-codesign 0.29.0](https://github.com/indygreg/apple-platform-rs/releases/tag/apple-codesign%2F0.29.0) 构建 ARM64 来宾状态栏辅助程序。Windows 版工具压缩包和可执行文件都校验 SHA-256。来宾程序独立签名，HAP 仍使用本地 DevEco 签名。在已安装系统且有辅助程序的手机上，从启动页执行以下命令。

```powershell
./scripts/build.ps1 -WithGpu
./scripts/test-phone.ps1 -Target '<手机 HDC 标识>' -Runs 1
./scripts/test-boot.ps1 -Target '<手机 HDC 标识>' -Gpu -RequireStartup -MinFrames 2
```

如需测量点图标、长按或应用返回，先在同一来宾里操作，每次间隔至少一秒，最后一次触摸结束后再等一秒。运行 `./scripts/test-desktop.ps1 -Target '<手机 HDC 标识>' -Recent 3` 只读回看最近 3 条已完成的记录。数量可选 1 至 8 条，按先后顺序输出。`TouchUs` 是单调时钟的微秒值，`Direction` 标为 `Observed`，具体动作需要结合现场界面判断。记录过期、手势时间重叠或跨越桌面重启时，请重新采样。

主屏出现后，在第一页关闭弹窗，运行 `./scripts/test-desktop.ps1 -Target '<手机 HDC 标识>' -Pairs 2`。脚本检查窗口焦点和来宾显示区域，依次左滑和右滑两轮。它把面板日志的触摸时间与 RenderService 的 `ios-displaySurface` 记录对齐。每次统计触摸后第一秒内提交并呈现的画面，重复的呈现时间只计一次。首帧延迟包含手势识别时间，间隔分位数只覆盖该窗口内相邻的画面。这些数值不能直接换算为持续帧率。

- `Presented` 统计实际呈现，`Posts` 统计原生窗口成功提交。临近一秒边界提交的画面可能到下一秒才显示。
- `PostGapMaxMs` 是相邻两次成功提交到原生窗口的最长间隔，少于两次提交时留空。`GapMaxMs` 取自系统实际显示记录。对比这两项可以判断长间隔是否已经出现在窗口提交阶段。`SharedPosts` 是其中带共享帧计时的提交数，旧包未记录的字段留空。
- `ConvertMeanMs` 和 `RelayMeanMs` 是共享帧完成像素转换和交接的平均耗时。没有共享帧时留空。`NativeSubmitMeanMs` 是接收端向原生窗口提交的平均耗时。`NativeWriteMeanKiB` 是接收端每次成功提交时写入窗口的平均像素数据量，按 KiB 取整，旧版无记录时留空。这个数值不包含共享区写入、GPU 访问或其他内存流量。`FlushToPresentP50Ms` 从窗口提交时间戳算到系统实际呈现，取中位数。这些阶段有重叠，不能相加当成一次触摸延迟。
- 如果一次滑动跨了两页或停在负一屏，先回第一页再测。对照两轮相同手势时，分别保留初次和后续滑动结果。

在 Windows 安装 x86-64 MinGW-w64 并把 `g++` 加入 PATH 后，可用 `./scripts/test-frames.ps1` 离线验证共享内存分配、启动阶段、共享帧交接、分段更新、颜色转换、应用切换预算、重连和套接字回退。测试直接使用手机构建的分配器辅助函数和面板头文件。

## 在 Mac 上自行构建可选组件

以下命令取自固定版本的 [iDroid 构建流程](https://github.com/tiann/iDroid/blob/a749a5a11c5b209576969e65f9df2eae7563145c/.github/workflows/apk.yml)，包含安装、状态栏、DNS、音频和图形组件。上游使用 Xcode 27.2，需要 iPhoneOS、macOS 和 watchOS SDK。先用 `xcodebuild -version` 和 `xcodebuild -showsdks` 确认环境。请在新目录中执行。

```sh
set -eu
git init idroid-guest
cd idroid-guest
git remote add origin https://github.com/tiann/iDroid.git
git fetch --depth=1 origin a749a5a11c5b209576969e65f9df2eae7563145c
git checkout --detach FETCH_HEAD
scripts/build-audio.sh
scripts/build-installer.sh
scripts/build-dns.sh
scripts/gpu-sources.sh reims-vgpu
JOBS=$(sysctl -n hw.ncpu) scripts/build-gpu.sh bundle
cd build
COPYFILE_DISABLE=1 tar -cf ios.tar \
  guest-installer/idroid-installd \
  guest-installer/idroid-status-bar.dylib \
  guest-dns/idroid-dns \
  guest-audio/iDroidAudio.driver/iDroidAudio \
  guest-audio/iDroidAudio.driver/Info.plist \
  gpu/bundle/reims-graphics.bundle
python3 -m zipfile -c ../guest-local.zip ios.tar
shasum -a 256 ../guest-local.zip
```

将生成的 `idroid-guest/guest-local.zip` 复制到 Windows 项目的 `out/tools/guest-local.zip`。将 Mac 上输出的摘要传给 `-LocalGuestSha256`。摘要用于确认传输前后文件一致，无法证明来源或编译所用的提交。请只使用自己信任的构建，不要覆盖 `guest.zip`。

原版 iDroid 组件仅补齐缺失文件，已有同名文件且内容不同时保留原文件并报错。自编译的 `orchard-status` 可以更新，要求旧文件与本地 `system/orchard-status.sha256` 记录一致。请先确认系统卷对应的构建，避免丢失数据。

本项目已用原版 arm64e 文件重新打包，验证本地归档的校验、提取和 HAP 构建。上面的 macOS 编译步骤尚未独立实测。
