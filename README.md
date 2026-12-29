# Riwo Drop

当前版本 **0.1.2**。从右上角菜单选择[检查更新](docs/usage.md#检查更新)。客户端优先使用 [Gitee](https://gitee.com/jin-xiaoqiang/riwo-drop/releases)，失败时尝试 [GitHub](https://github.com/username-nullptr/riwo-drop/releases)。维护者请参阅[发布更新](docs/packaging.md#发布更新)。

Riwo Drop 是一款局域网文件和文字分享应用。电脑之间可以自动发现分享，手机扫码即可收发文件，无需安装客户端。桌面端使用 C++20 和 Qt 6，内置 HTTP、HTTPS 和 WebSocket 服务。界面、插画和二维码均可离线使用。

## 快速体验

> **仅在所有直连网络都可信时开启分享。** 默认使用明文 HTTP。其他桌面客户端无需配对，即可在所有直连 IPv4 局域网查看并下载你发布或托管的文件。选择网页地址只决定二维码指向哪张网卡。[了解分享范围](docs/usage.md#分享范围)

1. 按[安装说明](docs/usage.md#选择安装包)打开应用。首次启动时分享已停止，默认有效期为 30 分钟。
2. 拖入文件，或按 `Ctrl+O` 选择文件。按 `Ctrl+N` 可新建文字便签。
3. 点击「开始分享」，选择手机能访问的 IPv4 地址。手机扫码后在「外部分享」中下载。另一台电脑可直接在 Riwo Drop 的「外部分享」中找到文件。
4. 手机网页选好文件后会在本机准备并发布，无需预先上传。电脑在「外部分享」中下载，确认文件已保存后再关闭手机网页。
5. 完成后点击「停止分享」。如果退出时仍在分享，下次启动可能自动恢复分享并生成新链接。

[电脑发给手机](docs/usage.md#电脑发给手机) · [手机发给电脑](docs/usage.md#手机发给电脑) · [两台电脑互传](docs/usage.md#两台电脑互传) · [找不到设备](docs/troubleshooting.md#找不到分享设备)

## 项目文档

| 文档 | 内容 |
| --- | --- |
| [使用手册](docs/usage.md) | 安装、分享范围、有效期、便签、在线预览、断点续传、快捷键和设置 |
| [常见问题与排查](docs/troubleshooting.md) | 无法启动、扫码失败、设备发现、网页文件恢复与下载问题 |
| [开发环境与构建](docs/development.md) | Windows、Linux 和 WSL 的依赖、Qt 路径、Riwo 配置、[界面交互规则](docs/development.md#界面交互规则)和翻译更新 |
| [架构与数据流](docs/architecture.md) | 模块关系图、代码入口、设备发现、HTTP 接口和文件生命周期 |
| [测试与验证](docs/testing.md) | 测试清单、环境设置、回归命令、版本验证记录和跨设备验收 |
| [跨平台打包与发布](docs/packaging.md) | CMake 安装、CPack 生成器、运行时自检、依赖及发布清单 |

## 构建与测试

默认通过 `find_package` 查找[已安装的 Riwo](docs/development.md#使用已安装的-riwo)。[联合开发](docs/development.md#联合开发)时可传入 `-DRIWO_SOURCE=/path/to/riwo`，直接编译指定源码。

从本仓库根目录执行。先按 [Windows](docs/development.md#windows) 或 [Linux 与 WSL](docs/development.md#linux-与-wsl) 的说明配置 Release 构建目录，再运行以下命令。

```sh
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
```

## 安装与打包

测试通过后运行 CPack，发布包写到 `build/packages/`。可选的安装包生成器需要在配置 CMake 前准备好。

```sh
cpack --config build/CPackConfig.cmake -C Release
```

| 平台 | 交付格式 | 0.1.2 发布前验证结果 |
| --- | --- | --- |
| Windows x64 | ZIP、NSIS 安装程序 | Qt 6.5.2，22 项测试通过，两个包解包后自检通过 |
| Linux x86-64 | TGZ、DEB | WSL2 Ubuntu 26.04.1，Qt 6.5.2，21 项测试通过，两个包解包后自检通过，TGZ 从 0.1.1 升级及失败回滚通过 |
| macOS | APP、DMG | 已有打包配置，尚未实机验证 |

以上验证未覆盖安装向导、系统安装与卸载。另见[版本验证记录](docs/testing.md#版本验证记录)、[运行时自检](docs/packaging.md#运行时自检)和[发布前检查](docs/packaging.md#发布前检查)。
