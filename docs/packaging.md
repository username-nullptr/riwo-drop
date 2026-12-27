# 跨平台打包与发布

[项目首页](../README.md) · [配置开发环境](development.md) · [测试与验证](testing.md) · [运行时自检](#运行时自检) · [发布前检查](#发布前检查)

## 生成发布包

在目标系统上按[构建指南](development.md)配置 Release 构建。以下命令从仓库根目录执行，假设构建目录为 `build`。Windows 和 Linux 共用 [CMake 安装规则](../cmake/Packaging.cmake)和 [Qt 部署清单](../cmake/QtRuntime.cmake)。

```sh
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
cpack --config build/CPackConfig.cmake -C Release
```

两种 [Riwo 依赖方式](development.md#选择-riwo-依赖)共用上述命令。打包时会从本次构建选用的 SDK 或源码构建结果中收集 Riwo 动态库。使用 `build-joint` 时，将命令中的 `build` 目录替换为 `build-joint`。

每一步成功后再执行下一步。CPack 会把安装内容暂存到独立目录，在 `build/packages/` 生成发布包。要先检查安装布局，可单独执行下列命令。使用空目录，避免旧文件掩盖缺失的依赖。

```sh
cmake --install build --config Release --prefix build/stage
```

`cmake --install` 只安装文件。要验证该目录，请手动执行[运行时自检](#运行时自检)。CPack 不依赖 `build/stage` 的内容。

| 目标平台 | CPack 生成器 | 1.0 产物 | 配置条件 |
| --- | --- | --- | --- |
| Windows x64 | `ZIP` | `RiwoDrop-Windows-x64.zip` | 默认生成，使用 Release 运行库 |
| Windows x64 | `NSIS` | `RiwoDrop-Windows-x64.exe` | 配置时找到 `makensis` |
| Linux x86-64 | `TGZ` | `RiwoDrop-Linux-x86_64.tar.gz` | 默认生成，文件名带目标处理器名称 |
| Debian / Ubuntu amd64 | `DEB` | `riwodrop_1.0_amd64.deb` | 配置时找到 `dpkg-shlibdeps` |
| macOS | `DragNDrop` | 包含 `RiwoDrop.app` 的 DMG | 使用 SDK 的 `macdeployqt`，尚未实机验证 |

安装可选打包工具后，保持其所在目录在 PATH 中，重新运行 CMake 配置。若只需一个格式，在 CPack 命令末尾加上生成器名称，例如 Windows 加 `-G ZIP`，Linux 加 `-G TGZ`。

## 安装目录与依赖

### Windows

主程序、Riwo 动态库、Qt DLL、MSVC 运行库、OpenSSL 3、nghttp2 和 `qt.conf` 位于同一目录。`platforms/`、`multimedia/`、`tls/`、`qml/`、`translations/`、`licenses/` 等子目录需一起分发。媒体播放使用 Windows 后端。

安装时报 `Missing runtime dependency` 时，在 CMake 缓存中核对 `DROP_SSL_DLL`、`DROP_CRYPTO_DLL` 和 `DROP_NGHTTP2_DLL`，分别指向与本次构建匹配的 `libssl-3-x64.dll`、`libcrypto-3-x64.dll` 和 `nghttp2.dll`。

### Linux

TGZ 使用解压目录作为前缀，DEB 通常使用 `/usr`。保留 `bin/RiwoDrop` 到实际程序的相对符号链接。

```text
bin/RiwoDrop -> ../lib/riwodrop/RiwoDrop
lib/riwodrop/
├── RiwoDrop
├── qt.conf
├── lib/
├── plugins/
├── qml/
├── translations/
└── licenses/
```

可执行文件通过 `$ORIGIN/lib` 加载应用目录中的 Riwo 和 Qt 动态库。`qt.conf` 指向自己的插件目录。Qt 多媒体使用 FFmpeg 后端。系统仍需提供兼容的 glibc、libstdc++、OpenSSL、nghttp2、图形和音频等依赖。

当前 1.0 的 DEB 在 Ubuntu 26.04.1 构建，依赖包括 `libc6 (>= 2.42)` 和 `libstdc++6 (>= 16)`。TGZ 同样受构建环境影响。若要支持更早的发行版，请在计划支持的最旧系统上构建，并到目标系统复测。

## 运行时自检

Windows 和 Linux 原生构建会在每个格式封包前执行 [CheckRuntime.cmake](../cmake/CheckRuntime.cmake)。它仅在自检子进程中清除 Qt、QML 和动态库搜索路径的环境覆盖，启用软件渲染，Windows 还会把 PATH 限定为系统目录。超时 30 秒或返回非零值会中止打包。交叉编译和 macOS 未启用此步骤。

也可对解压后的程序单独传入 `--check-runtime`。[程序入口](../src/main.cpp) 会使用临时配置，离屏加载主界面，不恢复日常分享。建议在没有 Qt SDK 环境变量的终端中复测，防止本机开发环境补齐缺失文件。

| 退出码 | 检查结果 | 失败时先检查 |
| --- | --- | --- |
| 0 | 所有检查通过 | 继续验证真实窗口、网络和音视频 |
| 1 | 临时配置目录创建失败 | 临时目录权限和剩余空间 |
| 2 | 主界面没有加载出根对象 | QML 导入错误、Qt Quick Basic、布局和对话框模块 |
| 3 | `VideoPreview.qml` 未就绪 | Qt Multimedia 的 QML 模块和依赖 |
| 4 | 媒体播放器不可用 | 多媒体插件及其系统依赖 |
| 5 | Qt 无法提供 TLS | TLS 插件和对应运行库 |
| 6 | 无法加载 `qt_zh_CN` | `translations/qt_zh_CN.qm`、`qt.conf` 和 SDK 翻译源文件 |

若系统加载器或 Qt 平台插件在启动阶段失败，进程可能在进入自检逻辑前就退出。此时请先看[启动问题](troubleshooting.md#程序无法启动)。

### 检查 Windows ZIP

以下 PowerShell 示例从仓库根目录执行，使用新的临时目录解压。等待 GUI 子进程返回后读取退出码。

```powershell
$dir = Join-Path $env:TEMP ("RiwoDrop-" + [guid]::NewGuid())
Expand-Archive -LiteralPath ./build/packages/RiwoDrop-Windows-x64.zip -DestinationPath $dir
$exe = Join-Path $dir "RiwoDrop-Windows-x64/RiwoDrop.exe"
$check = Start-Process -FilePath $exe -ArgumentList "--check-runtime" -WindowStyle Hidden -PassThru -Wait
if ($check.ExitCode -ne 0) { throw "Riwo Drop runtime check failed ($($check.ExitCode))" }
```

### 检查 Linux TGZ 和 DEB

下面的命令只解压文件。若只生成了 TGZ，执行至第一条自检即可。两次自检均应返回 0。

```sh
(
  set -e
  dir=$(mktemp -d) || exit 1
  tar -xzf build/packages/RiwoDrop-Linux-x86_64.tar.gz -C "$dir"
  "$dir/RiwoDrop-Linux-x86_64/bin/RiwoDrop" --check-runtime
  deb=build/packages/riwodrop_1.0_amd64.deb
  dpkg-deb -f "$deb" Depends
  dpkg-deb -x "$deb" "$dir/deb"
  "$dir/deb/usr/bin/RiwoDrop" --check-runtime
)
```

## 发布前检查

- [ ] 核对 [CMake 项目版本](../CMakeLists.txt)、生成的文件名、架构及「关于」页版本。Windows 和 TGZ 的文件名没有版本号，归档时按版本分目录保存。
- [ ] 保存每个平台的 [CTest 结果](testing.md#运行测试)。确认没有漏掉网页测试，使用实际交付文件完成解压和自检。
- [ ] 在目标系统验证首次启动、安装与卸载、托盘、文件选择、中文与其他语言、音视频播放和[跨设备传输](testing.md#跨设备验收)。记录尚未执行的项目。
- [ ] 核对随包分发的[许可文件](../licenses/)，包括 [Riwo](../licenses/Riwo.txt)、[OpenSSL](../licenses/OpenSSL.txt)、[nghttp2](../licenses/nghttp2.txt) 和 [Qt 第三方声明](../licenses/Qt-ThirdParty.txt)。准备匹配的组件源码并记录校验和。

CPack 只生成应用包，配套源码归档需要另外准备。

Windows 便携包使用动态链接的 Qt 6.5.2。发布此版本时请在同一下载位置提供 `RiwoDrop-Windows-x64.zip` 和 `RiwoDrop-Qt-6.5.2-sources.zip`，保留 [Qt 声明和替换说明](../licenses/Qt.txt)。配套源码包包含 Qt Base、Qt Declarative、Qt SVG、Qt Translations、Qt WebSockets 的[官方源码归档](https://download.qt.io/archive/qt/6.5/6.5.2/submodules/)、Qt 6.5.2 SDK 中的 Qt Multimedia 模块源码及各归档的校验和。更换 Qt 版本、组件或构建方式后，需重新核对授权、第三方声明和对应源码。详见 [Qt 开源许可说明](https://www.qt.io/development/open-source-lgpl-obligations)。

Linux 安装时会将 [Qt-Linux.txt](../cmake/Qt-Linux.txt) 作为 `licenses/Qt.txt` 放入应用目录。Windows 版的 Qt 源码归档未覆盖全部 Linux 组件。发布 Linux 包前，按实际分发的 Qt、媒体后端、编解码器和 ICU 逐项核对对应源码及声明。
