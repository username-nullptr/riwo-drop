# 打包与发布

[首页](../README.md) · [开发环境](development.md) · [测试](testing.md) · [运行时自检](#运行时自检) · [发布前检查](#发布前检查)

在目标平台用 Release 配置构建。准备发布时，先确定版本和更新源，再打包、解包验证，最后上传同一批附件。只需要本地测试包时，可以直接[生成发布包](#生成发布包)。

## 版本和更新源

| 配置位置 | 如何设置 |
| --- | --- |
| [CMakeLists.txt](../CMakeLists.txt) 中的 `project` | 设置三段版本号 `X.Y.Z`。正式版使用标签 `vX.Y.Z`，版本需高于已发布的正式版 |
| `RIWODROP_PRERELEASE` | 预览版可传 `-DRIWODROP_PRERELEASE=beta.1`，使用标签 `vX.Y.Z-beta.1`。构建正式版时用 `-DRIWODROP_PRERELEASE=` 清空缓存 |
| `RIWODROP_GITEE_REPO`、`RIWODROP_GITHUB_REPO` | 主源和备用源，格式为 `所有者/仓库`。留空可禁用对应源 |
| `RIWODROP_UPDATE_KEY` | 可选的 Ed25519 原始公钥，32 字节，写成 64 个十六进制字符。启用前准备好[签名流程](#签名和附件) |

客户端默认只检查正式版。开启「使用预览版」后，客户端从最近 30 条发行记录中选择最高版本，跳过草稿。相同三段版本号下，正式版优先于带后缀的预览版。

## 生成发布包

按[开发指南](development.md)配置 `build/`。CMake 在配置时检查可用的打包工具，后装工具需要重新配置。两种 Riwo 依赖方式共用[安装规则](../cmake/Packaging.cmake)。

| 平台 | 生成器和文件名 | 条件 |
| --- | --- | --- |
| Windows x64 | `ZIP` → `RiwoDrop-Windows-x64.zip` | 默认 |
| Windows x64 | `NSIS` → `RiwoDrop-Windows-x64.exe` | 找到 `makensis` |
| Linux x86-64 | `TGZ` → `RiwoDrop-Linux-x86_64.tar.gz` | 默认，名称随目标处理器变化 |
| Debian 或 Ubuntu amd64 | `DEB` → `riwodrop_<版本>_amd64.deb` | 找到 `dpkg-shlibdeps` |
| macOS | `DragNDrop` → `RiwoDrop-macOS-<架构>.dmg` | 使用 `macdeployqt`，尚未实机验证 |

从项目根目录依次运行，每一步成功后再继续。

```sh
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
cpack --config build/CPackConfig.cmake -C Release
```

CPack 默认在 `build/packages/` 生成程序包和同名 `.sha256` 文件。只打一个格式可追加 `-G ZIP` 或 `-G TGZ`。建议用 `-B` 指定本次发布的独立目录，避免混入其他版本的文件。

Windows 的 `dist/` 是展开后可直接运行的目录。需要本地副本时，把本次 ZIP 内 `RiwoDrop-Windows-x64/` 的全部内容复制到空的 `dist/`。将 `dist/` 整体压缩得到的 `dist.zip` 可用于手动解压。自动更新使用 CPack 生成的 `RiwoDrop-Windows-x64.zip`，旧客户端会按同名顶层目录提取。只改 ZIP 文件名无法改变内部路径。

Linux x86-64 发布包默认启用 `RIWODROP_UBUNTU_1804`。按[Ubuntu 18.04 构建流程](linux-1804.md)准备 Qt 和依赖，再运行上面的命令。CPack 用 GNU `objdump` 检查主程序、更新助手、OCR、插件及私有库。需要高于 glibc 2.27 的符号，或包内 GCC 运行库缺少所需符号版本时，封包会失败。检查通过后仍需在目标系统安装和运行。

要检查安装布局，可运行 `cmake --install build --config Release --prefix build/stage`，选择空目录作为前缀。该命令只安装文件。CPack 使用自己的暂存目录。

## 安装目录与依赖

- **Windows** 将主程序、更新助手、Riwo、Qt、MSVC 运行库、OpenSSL 3、nghttp2 和 `qt.conf` 放在同一目录。保留插件、QML、翻译和许可子目录。遇到 `Missing runtime dependency` 时，检查 `DROP_SSL_DLL`、`DROP_CRYPTO_DLL` 和 `DROP_NGHTTP2_DLL` 是否指向对应架构的 DLL。
- **Linux** 的入口为 `bin/RiwoDrop -> ../lib/riwodrop/RiwoDrop`。TGZ 使用解压目录，DEB 使用 `/usr` 作为前缀。程序通过 `$ORIGIN/lib` 加载 Riwo、Qt 和私有依赖，通过 `qt.conf` 定位插件。保留 Riwo 和 OpenSSL 的相对符号链接。系统提供 glibc、证书、图形和音频依赖。

### 离线 OCR

Windows 和 Linux x64 保持[默认 OCR 配置](development.md#离线文字识别)，配置日志应显示 `RiwoDrop OCR: PP-OCRv5 CPU (compact)`。主程序旁的 `ocr/` 包含 ONNX Runtime、一个检测模型和四个识别模型。保留整个目录、`licenses/PP-OCR-notices.txt`、`licenses/Tesseract.txt` 中的 Apache 许可文本和 `licenses/onnxruntime/`。CPack 封包前校验运行库和五个模型的 SHA-256。

打包前运行 `ctest --test-dir build -C Release -R "^(screenshot|ocr|ocr_bundled|ocr_optimized)$" --output-on-failure --no-tests=error`，确认四项都已执行并通过。

### Windows 原生视频插件

使用 MSVC 和 Qt 6.5.2 时，CMake 会查找 SDK 旁的 `../Src/qtmultimedia`，在构建目录里[重建 Windows 插件](../cmake/windowsmedia/CMakeLists.txt)，修复暂停时跳转偶发等待约 5 秒的问题。需要对应版本的 Qt 私有头文件。源码放在其他位置时，配置时传入 `"-DRIWODROP_QTMULTIMEDIA_SOURCE=C:/work/qtmultimedia-everywhere-src-6.5.2"`。没有找到源码或显式传入空路径时，构建会警告并使用原版插件，包内没有该修复。其他 Qt 版本继续使用各自的 SDK 插件。

发布前确认配置日志包含 `Building Windows media plugin with paused seek fix`，并运行[原生视频回归](testing.md#windows-视频纹理共享)。解包后核对 `multimedia/windowsmediaplugin.dll` 与 `build/qtmedia/Release/multimedia/windowsmediaplugin.dll` 的摘要一致，保留 `licenses/windowsmedia/CMakeLists.txt` 和[重建说明](windows-sources.md)。默认 FFmpeg 后端保持不变。

### WebP 插件

在 [Qt 部署清单](../cmake/QtRuntime.cmake) 中核对 Qt PDF、`qpdf`、`qtiff` 和 `qwebp`。旧版 SDK 若仍捆绑早于 1.3.2 的 libwebp，可使用项目的[插件工程](../cmake/webp/CMakeLists.txt)和匹配的 qtimageformats 源码单独构建。Windows 示例沿用[开发环境](development.md#windows)中的 `$qt`。

```powershell
cmake -S cmake/webp -B build-webp -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt" "-DQT_IMAGEFORMATS_SOURCE=$qt/../Src/qtimageformats"
cmake --build build-webp --target qwebp --parallel 4
cmake -S . -B build "-DRIWODROP_WEBP_PLUGIN=$PWD/build-webp/qwebp.dll"
```

插件工程会下载并校验 libwebp 1.6.0。离线时在第一条命令中指定 `-DFETCHCONTENT_SOURCE_DIR_LIBWEBP=/path/to/libwebp-1.6.0`。Linux 对应文件为 `libqwebp.so`。`RIWODROP_WEBP_PLUGIN` 只影响安装和打包，不会替换开发环境中的插件。

## 运行时自检

Windows 和 Linux 原生构建在每次封包前运行 [CheckRuntime.cmake](../cmake/CheckRuntime.cmake)。子进程清除开发环境中的搜索路径覆盖，使用软件渲染。Windows 还会分别检查默认、FFmpeg 和 Windows 原生媒体后端。单次检查超过 30 秒或退出码非零会中止打包。交叉编译和 macOS 不执行这一步。

[程序入口](../src/main.cpp)在单实例检查前处理 `--check-runtime`，使用临时配置离屏加载主窗口。根据检查目的选择下列一种调用方式。要同时核对资源和版本，请分两次执行。

| 传给 RiwoDrop 的参数 | 检查内容 |
| --- | --- |
| `--check-runtime` | 检查主界面、视频组件、媒体后端、TLS、Qt 翻译和解码插件。解压后的程序可以独立执行 |
| `--check-runtime <项目根目录>/src` | CPack 使用此方式。先逐字节比对 [receiverFiles()](../src/web/receiverpage.cpp) 列出的 HTML 和脚本，再检查运行环境。程序会自行追加 `web/` |
| `--check-runtime --expect-version=0.2.0` | 比对程序内置版本并检查运行环境。替换为目标版本，不带标签的 `v`，预览版保留后缀，例如 `0.2.0-beta.1` |

自检最多接受一个附加参数。多传参数会走正常启动流程。重复启动提示由 [instance 测试](testing.md#独立测试程序)覆盖，OCR 模型由封包脚本另行检查。

| 退出码 | 检查结果或排查方向 |
| --- | --- |
| 0 | 自检通过。真实窗口、播放和网络仍需实测 |
| 1 | 无法创建临时目录，检查权限和磁盘空间 |
| 2 | 主界面未加载，检查 QML 导入、Quick Basic、Layouts 和 Dialogs |
| 3 | `VideoPreview.qml` 未就绪，检查 Qt Multimedia 的 QML 模块 |
| 4 | 播放器不可用，检查多媒体插件和依赖 |
| 5 | 无法创建 TLS 客户端上下文，检查 OpenSSL 运行库 |
| 6 | 无法加载 Qt 中文翻译，检查 `translations/qt_zh_CN.qm` 和 `qt.conf` |
| 7 | 图片或 PDF 解码不可用，检查 `qwebp`、`qtiff`、`qpdf` 和 Qt PDF |
| 8 | 指定目录内的网页资源缺失或与内嵌版本不同，请核对源码目录并重新编译、打包 |
| 9 | `--expect-version` 的值与程序内置版本不一致，核对版本号、预览版后缀和实际执行的文件 |

程序在自检前就退出时，先查[系统依赖和平台插件](troubleshooting.md#程序无法启动)。封包成功后，使用没有配置 Qt SDK 的终端，对实际分发包再做一次解压验证。

### Windows ZIP

```powershell
$dir = Join-Path $env:TEMP ("RiwoDrop-" + [guid]::NewGuid())
Expand-Archive -LiteralPath ./build/packages/RiwoDrop-Windows-x64.zip -DestinationPath $dir
$exe = Join-Path $dir "RiwoDrop-Windows-x64/RiwoDrop.exe"
$check = Start-Process -FilePath $exe -ArgumentList "--check-runtime" -WindowStyle Hidden -PassThru -Wait
if ($check.ExitCode -ne 0) { throw "Riwo Drop runtime check failed ($($check.ExitCode))" }
```

### Linux TGZ 和 DEB

以下示例使用 x86-64 包，假定目录中只有一个匹配的 DEB。只生成 TGZ 时可省略 `set --` 及其后的 DEB 检查。

```sh
(
  set -e
  dir=$(mktemp -d)
  tar -xzf build/packages/RiwoDrop-Linux-x86_64.tar.gz -C "$dir"
  "$dir/RiwoDrop-Linux-x86_64/bin/RiwoDrop" --check-runtime
  set -- build/packages/riwodrop_*_amd64.deb
  test "$#" -eq 1 && test -f "$1" || exit 1
  dpkg-deb -f "$1" Depends
  dpkg-deb -x "$1" "$dir/deb"
  "$dir/deb/usr/bin/RiwoDrop" --check-runtime
)
```

## 签名和附件

每个程序包都要上传同名 `.sha256`。保留 CPack 的原始文件名，例如 `RiwoDrop-Windows-x64.zip` 和 `RiwoDrop-Windows-x64.zip.sha256`。[更新器](../src/updates/updates.cpp)根据安装位置和系统选择包。Windows 程序旁有 `Uninstall.exe` 时匹配安装版，Linux 程序位于 `/usr/lib/riwodrop` 时匹配 DEB。

Windows 应用内更新从临时目录运行当前版本的 `RiwoUpdater.exe`。助手等待原进程退出，重新校验下载包的 SHA-256，然后按 [NSIS 命令行约定](https://nsis.sourceforge.io/Docs/Chapter3.html#installerusage)使用 `/S /D=<原安装目录>`。目录参数须放在最后，含空格时也不加引号。保留安装器的管理员清单，关闭安装前卸载选项。只有安装器成功退出、目标版本与运行时自检均通过后，自动重启模式才会以原用户身份打开新版。旧客户端首次升级到支持该流程的版本时仍使用旧版更新方式。

默认构建通过 HTTPS 获取附件并校验摘要。如果已发布的客户端内置公钥，还必须附上 `.sha256.sig`。签名覆盖实际标签的 UTF-8 字节（保留开头的 `v`）、一个 LF 和校验文件的原始字节。签名文件是 64 字节的二进制数据。

下面的 Bash 示例使用 OpenSSL 3。先确认当前提交上的标签与发行标签一致，设置 `SIGNING_KEY` 指向发布者保管的 Ed25519 私钥 PEM，并确保输入目录只含本次发布的文件。

```sh
(
  set -eu
  tag=$(git describe --tags --exact-match)
  input=$(mktemp)
  trap 'rm -f "$input"' EXIT
  for sum in build/packages/*.sha256; do
    { printf '%s\n' "$tag"; cat "$sum"; } > "$input"
    openssl pkeyutl -sign -rawin -inkey "$SIGNING_KEY" -in "$input" -out "$sum.sig"
  done
)
```

## 发布前检查

- [ ] 核对「关于」、更新助手、标签、目标架构和包名。保留本次 [CTest 报告](testing.md#运行测试)及解包自检结果。
- [ ] 在目标系统验证安装、卸载、首次启动、托盘、文件选择、语言、音视频和[跨设备收发](testing.md#跨设备验收)。
- [ ] 用上一版本验证[便携版升级和回滚](testing.md#构建与升级回归)。`RiwoUpdater` 先单独自检候选包，成功后替换文件并再次自检。替换或第二次自检失败会尝试回滚。恢复失败请保留缓存中的 `updates/update-*/backup`。
- [ ] 核对[许可文件](../licenses/)、[Linux 组件声明](../licenses/linux/)、[Qt 说明](../cmake/Qt-Linux.txt)和[关于页](../src/qml/settings/AboutSheet.qml)。确认包内 `licenses/` 包含对应的 [Windows](windows-sources.md) 或 [Linux](linux-sources.md) 多媒体插件重建说明，源码地址、校验值和编译选项与实际分发组件一致。

## 发布和复查

在 [Gitee](https://gitee.com/jin-xiaoqiang/riwo-drop/releases) 和 [GitHub](https://github.com/username-nullptr/riwo-drop/releases) 创建同标签的公开发行版，填写更新说明，上传同一批附件。预览版在两处都勾选预发行。只有 Git 标签时，客户端无法取得安装包。

发布后用独立目录中的上一版本执行「检查更新」，验证下载、取消、校验、安装和重启。再断开主源测试备用源。主源已给出版本但缺少附件时，备用源的标签必须与主源一致。
