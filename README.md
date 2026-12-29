# 果园实验室 · OrchardLab

在鸿蒙手机上研究 iOS 用户空间的兼容性。工程以原生 HAP、ArkTS、HarmonyOS Native SDK 和 C++20 实现，基于 [tiann/iDroid](https://github.com/tiann/iDroid) 的用户态内核。仅使用原生鸿蒙进程，不依赖 Android 兼容容器。

## P0 · 交叉编译

Windows 上安装 DevEco Studio 和 Git 后，在项目根目录用 PowerShell 7 运行 `./scripts/build-core.ps1`。脚本将上游下载到 `vendor/idroid`，核对 `upstream.lock` 指定的版本，应用 `patches/` 下的兼容修改，在 `out/kernel` 生成供宿主集成用的 ARM64 动态库。SDK 从 DEVECO_HOME 和 DEVECO_SDK_HOME 读取。

仓库只保存本项目源码、补丁和去标识的实验记录。签名材料、生成的 build-profile.json5、上游工作副本、参考项目、日志、固件和编译目录不纳入版本控制。上游的名称和图标约束见 [TRADEMARKS.md](https://github.com/tiann/iDroid/blob/main/TRADEMARKS.md)。

## P1 · 原生手机测试

目前可以在鸿蒙手机上运行原生检查。所测手机报告不支持 Native 子进程，且整段客体地址空间预留失败。[真机记录](docs/phone.md) 列出了各项结果。尚未启动 iOS。

1. 运行 `./scripts/prepare.ps1` 生成本地工程配置。使用已有的 DevEco Studio 或 DevEco CLI 为本工程配置手机调试签名。
2. 运行 `./scripts/build.ps1`，自动检查包类型、ARM64 库、子进程导出入口和依赖。没有签名配置时可生成未签名包进行离线检查。
3. 运行 `./scripts/test-phone.ps1 -Target '<手机 HDC 标识>'`。脚本校验设备必须为 phone，覆盖安装本项目的调试包、重启本应用并检查本轮日志。可将标识保存到本地 `out/phone.local` 以省略参数。最新报告写入 `out/logs/phone.txt`。

研究代码采用 GPL-3.0-or-later。项目不附带 Apple 软件。
