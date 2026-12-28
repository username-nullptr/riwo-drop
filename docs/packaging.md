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

| 目标平台 | CPack 生成器 | 0.1.2 产物 | 配置条件 |
| --- | --- | --- | --- |
| Windows x64 | `ZIP` | `RiwoDrop-Windows-x64.zip` | 默认生成，使用 Release 运行库 |
| Windows x64 | `NSIS` | `RiwoDrop-Windows-x64.exe` | 配置时找到 `makensis` |
| Linux x86-64 | `TGZ` | `RiwoDrop-Linux-x86_64.tar.gz` | 默认生成，文件名带目标处理器名称 |
| Debian / Ubuntu amd64 | `DEB` | `riwodrop_0.1.2_amd64.deb` | 配置时找到 `dpkg-shlibdeps` |
| macOS | `DragNDrop` | 包含 `RiwoDrop.app` 的 DMG | 使用 SDK 的 `macdeployqt`，尚未实机验证 |

安装可选打包工具后，保持其所在目录在 PATH 中，重新运行 CMake 配置。若只需一个格式，在 CPack 命令末尾加上生成器名称，例如 Windows 加 `-G ZIP`，Linux 加 `-G TGZ`。

## 发布更新

1. 在 [CMakeLists.txt](../CMakeLists.txt) 中设置三段版本号，按上文构建并运行 CPack。发行标签可用 `v0.1.2`，应用按数字逐段比较，默认仅提示更高的正式版本。旧版 `1.0` 不会被视为低于 `0.1.2`。
2. 在 [Gitee](https://gitee.com/jin-xiaoqiang/riwo-drop/releases) 和 [GitHub](https://github.com/username-nullptr/riwo-drop/releases) 以同一标签创建公开正式发行版，填写 Markdown 更新说明。客户端只显示图片的替代文字，不渲染内嵌 HTML。链接请使用完整的 HTTP 或 HTTPS 地址。将**同一批文件**上传至两个发行版，保留 CPack 文件名和目录结构。除了 Git 标签，还需在两边分别发布附件。
3. 每个包都要附上 CPack 生成的同名 `.sha256` 文件。例如 Windows 便携版上传 `RiwoDrop-Windows-x64.zip` 和 `RiwoDrop-Windows-x64.zip.sha256`。校验文件包含 64 位十六进制摘要、空格及原始文件名。另请核对[许可和源码清单](#发布前检查)。
4. 用安装在独立目录的上一版本手动「检查更新」，验证下载、取消、安装和重启。断开主源后复测备用源。若主仓库没有更新包而镜像有，客户端只接受与主仓库相同的标签。两个仓库都没有公开正式发行版时，检查会提示无法获取发行版。

发布预览版时，在两个仓库勾选预发行选项。建议使用带后缀的标签。例如项目版本为 `0.1.2` 时，配置 CMake 加上 `-DRIWODROP_PRERELEASE=beta.1`，构建后使用标签 `v0.1.2-beta.1`。主程序和更新助手中的版本必须匹配标签。构建正式版时清空该缓存项（`-DRIWODROP_PRERELEASE=`）。开启「使用预览版」的客户端会从最近 30 条发行记录中选择最高版本，忽略草稿。同一三段版本号的正式版高于带后缀的预览版。如果预览版使用纯数字标签，后续正式版需提高版本号。

默认构建信任配置的两个 HTTPS 仓库。SHA-256 可以检查文件完整性，但单独使用时无法识别同一仓库中被一起替换的更新包和摘要。建议在首次对外发布前设置 `-DRIWODROP_UPDATE_KEY=<64位十六进制公钥>`，将 Ed25519 原始公钥编入客户端。私钥由发布者离线保存。已配置公钥的客户端要求每个包另附 `.sha256.sig`，拒绝缺少签名或签名无效的自动安装。

签名内容是实际发行标签的 UTF-8 字节、一个 LF 字节和 `.sha256` 文件原始字节。签名文件为 64 字节二进制。以下示例使用 Bash 和 OpenSSL 3，`SIGNING_KEY` 指向本地 Ed25519 私钥 PEM 文件。

```sh
set -e
tag=v0.1.2
input=$(mktemp)
trap 'rm -f "$input"' EXIT
for sum in build/packages/*.sha256; do
  { printf '%s\n' "$tag"; cat "$sum"; } > "$input"
  openssl pkeyutl -sign -rawin -inkey "$SIGNING_KEY" -in "$input" -out "$sum.sig"
done
```

Windows ZIP 和 Linux TGZ 的 `RiwoUpdater` 从解压后的暂存目录运行，最多等待主进程退出 60 秒。它只替换包中包含的应用文件，备份被覆盖的文件，并对安装结果运行 `--check-runtime`。复制失败或自检失败时尝试回滚。如果恢复也失败，请保留应用缓存 `updates/update-*/backup` 以供手动恢复。NSIS、DEB 和 DMG 由系统安装流程处理。

Linux 便携版更新时，请保留归档里的动态库软链接。更新助手只接受应用库目录内由 Riwo 的 core、system、crypto、http 和 websocket 模块生成的同目录版本链接，例如 `lib/libriwo.core.so.2 -> libriwo.core.so.2.0.0`。目标必须是同一模块、同一主版本的普通文件。更新和回滚会保留相对链接。

## 安装目录与依赖

### Windows

主程序、Riwo 动态库、Qt DLL、MSVC 运行库、OpenSSL 3、nghttp2 和 `qt.conf` 位于同一目录。`platforms/`、`multimedia/`、`tls/`、`qml/`、`translations/`、`licenses/` 等子目录需一起分发。Qt 6.5.2 默认选择 `multimedia/ffmpegmediaplugin.dll`，保留 `windowsmediaplugin.dll` 作为备用。Windows 自检会分别验证默认选择、FFmpeg 和 Windows 原生后端。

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

此前 1.0 的 DEB 在 Ubuntu 26.04.1 构建，依赖包括 `libc6 (>= 2.42)` 和 `libstdc++6 (>= 16)`。TGZ 同样受构建环境影响。若要支持更早的发行版，请在计划支持的最旧系统上构建，并到目标系统复测。

## WebP 插件

Windows 和 Linux 安装目录包含 Qt PDF、`qpdf`、`qtiff` 和 `qwebp`。请确认 SDK 的 WebP 插件已包含 [CVE-2023-4863 修复](https://www.qt.io/blog/two-qt-security-advisorys-gdi-font-engine-webp-image-format)。使用未修补的 Qt 6.5.2 SDK 时，可用匹配版本的 qtimageformats 源码和 libwebp 1.6.0 单独构建插件，无需修改 SDK。以下示例沿用开发环境中的 Qt 安装路径，使用 Ninja。

```powershell
cmake -S cmake/webp -B build-webp -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt" "-DQT_IMAGEFORMATS_SOURCE=$qt/../Src/qtimageformats"
cmake --build build-webp --target qwebp --parallel 4
cmake -S . -B build "-DRIWODROP_WEBP_PLUGIN=$PWD/build-webp/qwebp.dll"
```

插件工程首次配置会下载并校验 libwebp 源码。离线构建可传入 `-DFETCHCONTENT_SOURCE_DIR_LIBWEBP=/path/to/libwebp-1.6.0`。Linux 传入重建的 `libqwebp.so`。应用的 `RIWODROP_WEBP_PLUGIN` 只覆盖安装和打包阶段使用的文件。按实际分发版本核对 [依赖声明](../licenses) 和源码归档。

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
| 7 | 图片或 PDF 插件缺失 | `imageformats` 下的 `qwebp`、`qtiff`、`qpdf` 及其依赖，包括 Qt PDF |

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
  deb=build/packages/riwodrop_0.1.2_amd64.deb
  dpkg-deb -f "$deb" Depends
  dpkg-deb -x "$deb" "$dir/deb"
  "$dir/deb/usr/bin/RiwoDrop" --check-runtime
)
```

## 发布前检查

- [ ] 核对 [CMake 项目版本](../CMakeLists.txt)、生成的文件名、架构及「关于」页版本。Windows 和 TGZ 的文件名没有版本号，归档时按版本分目录保存。
- [ ] 保存每个平台的 [CTest 结果](testing.md#运行测试)。确认没有漏掉网页测试，使用实际交付文件完成解压和自检。
- [ ] 在目标系统验证首次启动、安装与卸载、托盘、文件选择、中文与其他语言、音视频播放和[跨设备传输](testing.md#跨设备验收)。记录尚未执行的项目。
- [ ] 核对随包分发的[许可文件](../licenses/)，包括 [Riwo](../licenses/Riwo.txt)、[OpenSSL](../licenses/OpenSSL.txt)、[nghttp2](../licenses/nghttp2.txt) 和 [Qt 第三方声明](../licenses/Qt-ThirdParty.txt)。核对第三方组件的构建版本、上游源码链接和对应的分发许可。

## 第三方组件与上游源码

应用发行版上传各平台的程序包和对应的 `.sha256`。发行说明可使用下面的链接。

> Riwo Drop 使用 [Qt 6.5.2](https://download.qt.io/archive/qt/6.5/6.5.2/submodules/)。Windows 和 Linux 版使用 [FFmpeg 6.0](https://github.com/FFmpeg/FFmpeg/tree/n6.0)。Linux 版还使用 [Qt Wayland 6.5.2](https://download.qt.io/archive/qt/6.5/6.5.2/submodules/qtwayland-everywhere-src-6.5.2.tar.xz) 和 [ICU4C 56.1](https://github.com/unicode-org/icu/releases/tag/release-56-1)。在「关于」中选择组件可以查看许可并访问上游源码。

Qt 的通用模块包括 Qt Base、Declarative、Multimedia、Image Formats、PDF、SVG、Translations 和 WebSockets。Windows 和 Linux 的 Qt 6.5.2 多媒体插件静态链接 FFmpeg。对应的配置参数、上游归档地址和校验值见 [Windows 插件重建说明](windows-sources.md)和 [Linux 插件重建说明](linux-sources.md)，随各自平台的应用安装到 `licenses/`。

更换 SDK、组件或编译选项时，核对实际分发内容，更新[Windows 说明](../licenses/Qt.txt)、[Linux 说明](../cmake/Qt-Linux.txt)、[Linux 组件声明](../licenses/linux/) 和[关于页](../src/qml/AboutSheet.qml)。上游链接便于查阅源码。分发前仍需核对所用许可对源码可用性和重新链接的要求，参见 [Qt 许可 FAQ](https://www.qt.io/faq/qt-open-source-licensing) 和 [FFmpeg 许可说明](https://ffmpeg.org/legal.html)。
