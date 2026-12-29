# 果园实验室 · OrchardLab

在鸿蒙手机上研究 iOS 用户空间的兼容性。工程以原生 HAP、ArkTS、HarmonyOS Native SDK 和 C++20 实现，基于 [tiann/iDroid](https://github.com/tiann/iDroid) 的用户态内核。仅使用原生鸿蒙进程，不依赖 Android 兼容容器。

## P0 · 交叉编译

Windows 上安装 DevEco Studio 和 Git 后，在项目根目录用 PowerShell 7 运行 `./scripts/build-core.ps1`。脚本将上游下载到 `vendor/idroid`，核对 `upstream.lock` 指定的版本，应用 `patches/` 下的兼容修改，在 `out/kernel` 生成供宿主集成用的 ARM64 动态库。SDK 从 DEVECO_HOME 和 DEVECO_SDK_HOME 读取。

仓库只保存本项目源码、补丁和去标识的实验记录。签名材料、生成的 build-profile.json5、上游工作副本、参考项目、日志、固件和编译目录不纳入版本控制。上游的名称和图标约束见 [TRADEMARKS.md](https://github.com/tiann/iDroid/blob/main/TRADEMARKS.md)。

研究代码采用 GPL-3.0-or-later。项目不附带 Apple 软件。
