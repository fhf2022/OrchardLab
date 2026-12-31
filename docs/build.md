# 构建选项与辅助程序

先按 [README](../README.md#在手机上复现) 准备 DevEco 和调试签名。在仓库根目录用 PowerShell 7 选择下列一种方式构建。各构建共用原生 ARM64 内核和 fwprep。辅助程序与 GPU 是两个独立的构建选项。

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

在上述构建命令上加 `-WithGpu` 可打包鸿果的 OHOS 图形组件。首次运行会准备 Rust 工具链并编译，后续构建会校验并复用本地缓存。在已安装系统且有辅助程序的手机上，从启动页执行以下命令。

```powershell
./scripts/build.ps1 -WithGpu
./scripts/test-phone.ps1 -Target '<手机 HDC 标识>' -Runs 1
./scripts/test-boot.ps1 -Target '<手机 HDC 标识>' -Gpu -RequireStartup -MinFrames 2
```

在 Windows 安装 x86-64 MinGW-w64 并把 `g++` 加入 PATH 后，可用 `./scripts/test-frames.ps1` 离线验证启动阶段、共享帧交接、重连和套接字回退。此测试沿用手机构建所用的面板头文件。

## 在 Mac 上自行构建可选组件

以下命令取自固定版本的 [iDroid 构建流程](https://github.com/tiann/iDroid/blob/a749a5a11c5b209576969e65f9df2eae7563145c/.github/workflows/apk.yml)，只打包手机移植所需的四份文件。上游使用 Xcode 27.2，需要 iPhoneOS、macOS 和 watchOS SDK。先用 `xcodebuild -version` 和 `xcodebuild -showsdks` 确认环境。请在新目录中执行。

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
cd build
COPYFILE_DISABLE=1 tar -cf ios.tar \
  guest-installer/idroid-installd \
  guest-dns/idroid-dns \
  guest-audio/iDroidAudio.driver/iDroidAudio \
  guest-audio/iDroidAudio.driver/Info.plist
python3 -m zipfile -c ../guest-local.zip ios.tar
shasum -a 256 ../guest-local.zip
```

将生成的 `idroid-guest/guest-local.zip` 复制到 Windows 项目的 `out/tools/guest-local.zip`。将 Mac 上输出的摘要传给 `-LocalGuestSha256`。摘要用于确认传输前后文件一致，无法证明来源或编译所用的提交。请只使用自己信任的构建，不要覆盖 `guest.zip`。

安装器只补齐系统卷中缺失的辅助文件。如已有同名文件且内容不同，安装器会保留原文件并报错。请先确认系统卷对应的构建，避免丢失数据。

本项目已用原版 arm64e 文件重新打包，验证本地归档的校验、提取和 HAP 构建。上面的 macOS 编译步骤尚未独立实测。
