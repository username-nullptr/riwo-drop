# 测试与验收

[首页](../README.md) · [构建](development.md) · [选择测试](#按改动选择测试) · [桌面](#桌面窗口测试) · [网页](#网页测试) · [跨设备验收](#跨设备验收) · [打包](packaging.md)

## 运行测试

在项目根目录按[开发指南](development.md)配置 `build/`，保留 `RIWODROP_TESTS=ON`。先列出当前平台实际注册的测试，再运行全部用例。

```sh
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release -N
ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
```

失败时查看 `build/Testing/Temporary/LastTest.log`。保留构建目录，用下面的命令逐项重跑失败用例。需要给持续集成系统保存报告时，在全量测试命令后加 `--output-junit results.xml`。

```sh
ctest --test-dir build -C Release --rerun-failed -j 1 --output-on-failure
```

## 按改动选择测试

先根据下面的表找到 **CTest 名称**。构建时用可执行目标名，例如 `instance_test` 和 `window_test`。用 `ctest -R` 筛选时使用注册名，例如 `instance` 和 `desktop`。下面的示例适用于改动启动提示、拖放或共用控件后。

```sh
cmake --build build --config Release --parallel 4 --target instance_test window_test
ctest --test-dir build -C Release --output-on-failure --no-tests=error -R "^(instance|desktop|languages)$"
```

注册条件见 [CMakeLists.txt](../CMakeLists.txt) 和 [Ocr.cmake](../cmake/Ocr.cmake)。`hotkey_windows`、`video_windows` 仅在 Windows 注册。`ocr_bundled` 依赖内置 OCR，`mobile_receive` 取决于配置时找到的 Node.js。用 `ctest --test-dir build -C Release -N` 确认所需用例确实存在。

### 独立测试程序

| 测试源码 | CTest 名称 | 重点检查 |
| --- | --- | --- |
| [instance_test.cpp](../test/instance_test.cpp) | `instance` | 重复启动、锁目录不可用、退出后重启。用深浅两套主题遍历所有语言，检查提示布局、按钮和键盘关闭，以及第二个进程未初始化分享 |
| [relay_test.cpp](../test/relay_test.cpp) | `relay` | 范围请求、替换、版本拒绝、访问节点隔离、网页归属、撤销和过期 |
| [nearby_test.cpp](../test/nearby_test.cpp)、[catalog_test.cpp](../test/catalog_test.cpp) | `nearby`、`catalog` | 多网卡、加密发现、端口、清单刷新合并、乱序和断线恢复 |
| [proxy_test.cpp](../test/proxy_test.cpp) | `proxy` | 直连、HTTP CONNECT、SOCKS5、代理切换、Linux 环境变量与绕过规则、指纹和 IP 校验、拒绝、取消、超时及更新证书校验 |
| [download_test.cpp](../test/download_test.cpp) | `download`、`download_history` | 分片续传、直连回退、校验失败和副本保护。后者带 `--numbered-copies`，检查连续删除三个编号副本后 1,200 毫秒内恢复原件记录 |
| [tray_test.cpp](../test/tray_test.cpp) | `tray` | 托盘菜单、主题和操作 |
| [update_test.cpp](../test/update_test.cpp) | `updates` | 版本选择、主备切换、下载校验、安装和回滚 |

### 桌面窗口测试

[window_test.cpp](../test/window_test.cpp) 按参数分发测试，共用窗口和交互辅助函数见 [desktop.h](../test/window/desktop.h)。**修改下载进度时记得运行 `desktop`**，它还会执行文件拖放和启动恢复。

| CTest 名称 | 实现 | 重点检查 |
| --- | --- | --- |
| `desktop` | [sharing.cpp](../test/window/sharing.cpp)、[downloads.cpp](../test/window/downloads.cpp)、[preferences.cpp](../test/window/preferences.cpp) | 文件拖入和移出、纸飞机与提示、分享开关与网卡变化、下载进度操作、列表和设置恢复 |
| `download_ui` | [transfers.cpp](../test/window/transfers.cpp) | 网页分享进入外部列表、下载操作、冲突和网络预览计数 |
| `preferences` | [preferences.cpp](../test/window/preferences.cpp) | 关闭行为、网络选项、目录和设置持久化 |
| `window_motion`、`menu`、`about` | [shell.cpp](../test/window/shell.cpp) | 最大化和还原、标签指示线、圆角和最小化、标题栏菜单、版本及许可 |
| `themes`、`mobile_themes`、`languages` | [appearance.cpp](../test/window/appearance.cpp) | 桌面和网页配色、多语言布局 |
| `selection`、`scrolling`、`list_motion` | [lists.cpp](../test/window/lists.cpp) | 多选、滚动、动画、窄窗口、访问节点按钮和列对齐 |
| `preview`、`preview_modes` | [preview.cpp](../test/window/preview.cpp) | 长文分页、编辑、默认渲染、同名文件各自的选择和重启后的默认值 |
| `preview_formats` | [formats.cpp](../test/window/formats.cpp) | 表格编辑、保存冲突、图片、PDF、音频等格式 |
| `video`、`video_windows` | [video.cpp](../test/window/video.cpp) | 播放、拖动定位、断线重试、换版停播。Windows 分别使用 FFmpeg 和原生后端 |
| `windows_seek` | [windows_seek_test.cpp](../test/windows_seek_test.cpp) | 重建 Qt 6.5.2 原生插件时注册，在接近换帧的时刻暂停，跳转后检查蓝帧和暂停状态 |
| `screenshot`、`hotkey_windows` | [capture.cpp](../test/window/capture.cpp) | 前者使用离屏画布，后者检查 Windows 热键冲突、注册、消息和释放 |
| `ocr`、`ocr_bundled` | [window_test.cpp](../test/window_test.cpp) | 异步识别、语言模型和混排样图，见[截图与识别](#截图与识别) |
| `ocr_optimized` | [ocr_benchmark.cpp](../test/ocr_benchmark.cpp) | 工具栏图标、短文本保护、编号和并发识别 |

### 网页测试

[receive_test.mjs](../test/receive_test.mjs) 导入下列测试组。CTest 将它们合并为 `mobile_receive` 一项。单独运行一组时直接传入文件名，例如 `node --test test/receive/transfers.mjs`。

| 修改内容 | 测试文件 |
| --- | --- |
| 二维码、连接、标签页身份、重连和清单刷新 | [connection.mjs](../test/receive/connection.mjs)、[refresh.mjs](../test/receive/refresh.mjs) |
| 发布、编辑分享、直连回退、断点、访问节点和校验 | [publishing.mjs](../test/receive/publishing.mjs)、[transfers.mjs](../test/receive/transfers.mjs) |
| 图片、音视频、PDF、文档编辑、表格和长文分页 | [media.mjs](../test/receive/media.mjs)、[documents.mjs](../test/receive/documents.mjs)、[paging.mjs](../test/receive/paging.mjs) |
| 跨页多选、批量操作、目录和重名处理 | [selection.mjs](../test/receive/selection.mjs) |

[fixture.mjs](../test/receive/fixture.mjs) 直接加载源码，用模拟的浏览器对象、连接和时钟执行页面脚本。内嵌资源由[打包自检](packaging.md#运行时自检)比对，手机权限、实际扫码和跨设备传输见[跨设备验收](#跨设备验收)。

### 跨模块回归

修改访问节点显示后，可一起验证服务、桌面、网页和视频预览。只修改网页脚本时也可单独执行最后一行。

```sh
ctest --test-dir build -C Release --output-on-failure --no-tests=error -R "^(relay|download_ui|download|download_history|mobile_receive|list_motion|video|video_windows)$"
node --test test/receive_test.mjs
```

修改 HTTP 客户端后，运行下列用例。`proxy` 检查等待响应头时取消 GET 和销毁 HEAD 能否断开连接，同时验证其他请求能完成并复用连接。`download` 检查暂停时四个等待响应头的分片是否全部断开。`preview` 和 `video` 覆盖预览关闭和视频分段读取。

```sh
ctest --test-dir build -C Release --output-on-failure --no-tests=error -R "^(proxy|download|preview|video|video_windows|catalog|updates)$"
```

## 测试环境

- **缺少网页测试时**，检查 `node --version` 和 `build/CMakeCache.txt` 中的 `NODE_EXECUTABLE`。配置时 CMake 要求 Node.js 18.1 及以上版本。若测试报 `node:buffer` 没有导出 `File`，换用较新的 LTS 版本。更换路径后可运行 `cmake -S . -B build -U NODE_EXECUTABLE` 重新查找。
- **Windows 离屏测试**需要在当前终端找到 Qt 和第三方 DLL。文字显示方框或布局异常时，用 PowerShell 设置 `$env:QT_QPA_FONTDIR = "$env:WINDIR/Fonts"` 后复测。
- **Windows 原生窗口动画**可运行 `.\build\window_test.exe -platform windows --motion --native-resize`。测试窗口会短暂最大化再还原，观察是否闪烁。离屏测试只检查布局和动画状态。
- **Linux 与 WSL** 可用 `fc-match sans` 确认实际字体。改动布局后，分别用系统默认字体和 Ubuntu 字体检查最小窗口下的多语言布局。网络测试使用多个回环地址，有代理时可在子 shell 中设置直连。

```sh
(
  local_hosts=localhost,127.0.0.1,127.0.0.2,127.0.0.3,127.0.0.4,127.0.0.5,127.0.0.6,127.0.0.7,127.0.0.8,::1
  export no_proxy="$local_hosts${no_proxy:+,$no_proxy}"
  export NO_PROXY="$local_hosts${NO_PROXY:+,$NO_PROXY}"
  export QT_MEDIA_BACKEND=ffmpeg
  ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
)
```

### 截图与识别

修改截图交互时，运行 `screenshot`，按[区域截图](usage.md#区域截图)复查以下操作。

- 调整选区、切换主题、切换工具和重新框选。新截图、重新框选和重启后默认不选中工具。手动选择工具后应恢复各自设置。
- 在屏幕边缘再次点击七种工具，检查退出、移动选区和保留标注。再次点击粗细、主色、描边或表情时只复位该项。
- 检查字号下拉框、文字框伸缩和换行、重新编辑、选区四角和中央的描边文字、撤销、复制与关闭钉图。
- 分享图片便签，预览后重新标注，分别检查保存、另存和重启恢复。启用内置 OCR 时也检查识别面板位置和混排结果。

`ocr` 在引擎不可用时返回 77，CTest 将它标为跳过。`ocr_bundled` 检查 12 种语言、小字号混排和深色多行文字。系统缺少字形时，动态语言样图只检查数字及模型文件。固定样图 [ocr-mixed.pgm](../test/ocr-mixed.pgm) 和 [ocr-ko.pgm](../test/ocr-ko.pgm) 始终验证中英混排和韩文。

Windows 和 Linux x64 默认使用[多语言 PP-OCRv5 CPU 方案](development.md#离线文字识别)。该配置下，`ocr_bundled` 逐字比对[快捷键样图](../test/ocr-shortcut.png)的输出 `Ctrl+Shift+A Reset`，检查快捷键内部和按钮之间的空格。`ocr_optimized` 还会检查公式 `A + B = C` 的空格、深浅色主题的图标、单字符、比较符、纯数字编号、列表和并发识别。缺少必要字形时该测试会跳过，发布前请检查测试结果。`RIWODROP_BENCH_REPLAY` 可在不同机器上复测同一组像素。Windows 还保留了[检测与 Tesseract 混合方案](ocr-optimization.md)。

[权重量化和整窗图标测试](ocr-quantization.md)记录了三种模型配置、实际安装包和测试方法。`RIWODROP_BENCH_UI=1` 可从现有界面截图生成 12 张整窗对照。基准与识别会话均只使用 CPU。

[第三方软件截图测试](ocr-real-screens.md)使用固定的混合精度模型，分别检查独立图标误报、图标混入标签和短文本误删。可通过[截图清单](../test/ocr-real-screens.json)核验原图并回放。[第六轮过滤优化](ocr-icon-filter.md)记录了同图对照和[追加的 8 张截图](../test/ocr-real-extra.json)。

[第七轮工具栏优化](ocr-toolbar.md)沿用这 24 张截图，逐框核对变化，分别统计局部复核与整窗识别耗时。

### 界面截图

下面的命令只为本次测试开启截图。图片保存在测试工作目录，通常是 `build/`。

```sh
cmake -E env RIWODROP_SHOTS=1 ctest --test-dir build -C Release -R "^(instance|desktop|list_motion|themes)$" --output-on-failure --no-tests=error
```

- `instance` 生成 `qml-startup-<语言>-<主题>.png`，可对照深浅主题下的标题、提示和按钮。
- `desktop` 生成 `qml-flight.png` 和 `qml-flight-drag.png`，分别显示拖入文件前后的横幅。
- `list_motion` 生成 `qml-reader-active.png`、`qml-reader-narrow.png` 和 `qml-reader-tip.png`。

按[界面交互规则](development.md#界面交互规则)复查实际窗口。让文本、便签和长路径视频出现在同一页。访问节点数量从零变为非零再归零时，节点图标和数字应无底色，操作列保持对齐。检查鼠标悬停提示、键盘操作、触摸惯性及滚轮打断。

`themes` 会在同一组按钮上切换全部主题。查看 `qml-protection-themes.png`，每行的圆点代表该主题的主色。检查三级颜色与主色的区别。常规和悬停时，图标和文字与底色的对比度至少为 4.5∶1。边框和键盘焦点与面板、输入区域、悬停行、选中行的对比度至少为 3∶1。`mobile_themes` 核对网页收到的全部颜色与桌面一致。

共享保护回归还覆盖 `list_motion`、`preview_formats`、`download_ui`、`selection`、`video` 和 `mobile_receive`。窄窗口切换长译文后，确认分享按钮与路径仍需留出间隔。模拟访问中保存、同路径替换、覆盖和取消，检查确认前不会发布新文件或丢失草稿。启用截图后可查看 `qml-protection-*.png`。

### Windows 视频纹理共享

重建[Windows 原生插件](packaging.md#windows-原生视频插件)后，CTest 为 `windows_seek` 和 `video_windows` 优先加载构建目录中的插件。单独运行 `ctest --test-dir build -C Release -R "^windows_seek$" --repeat until-fail:20 --no-tests=error -V` 可查看每次暂停位置及跳转耗时。手动从开发目录启动程序或测试时，在当前 PowerShell 会话中优先指定修复版插件。已打包程序使用自身的 `qt.conf`。

```powershell
$env:QT_PLUGIN_PATH = (Resolve-Path ./build/qtmedia/Release).Path
```

常规 CTest 使用软件渲染。要检查真实图形设备，在 Windows 图形会话中用 PowerShell 运行以下命令。示例采用 Ninja 构建目录。前两次要求 D3D11 共享纹理，第三次要求 OpenGL 回退到普通视频帧。传帧方式不能证明硬件解码已开启。

```powershell
$video = (Resolve-Path test/colors.mp4).Path
cmake -E env --unset=QT_QUICK_BACKEND QT_MEDIA_BACKEND=ffmpeg QSG_RHI_BACKEND=d3d11 RIWODROP_TEST_TEXTURES=1 `
    ./build/window_test.exe -platform windows --video $video
cmake -E env --unset=QT_QUICK_BACKEND QT_MEDIA_BACKEND=windows QSG_RHI_BACKEND=d3d11 RIWODROP_TEST_TEXTURES=1 `
    ./build/window_test.exe -platform windows --video $video
cmake -E env --unset=QT_QUICK_BACKEND QT_MEDIA_BACKEND=windows QSG_RHI_BACKEND=opengl RIWODROP_TEST_TEXTURES=0 `
    ./build/window_test.exe -platform windows --video $video
```

## 跨设备验收

在可信且允许互访的局域网中准备两台电脑和两部手机，使用无敏感内容的样例。

1. 电脑 A 分享一条短便签和一个大文件。电脑 B 应自动发现两项。手机扫码后应能看到相同内容。
2. 电脑 B 用桌面端预览便签，加载完后保持打开至少 5 秒。A 仍应显示「1 个节点正在访问」。再在 B 上用两个浏览器标签页预览同一条便签，A 应显示 3 个节点、同一个 IP。关闭两个标签页，数字应回到 1。关闭桌面预览后，详情短暂显示「刚刚访问」，随后隐藏图标。
3. B 下载大文件，中途暂停再继续，完成后核对内容。A 取消该文件的分享，B 的副本仍应可用。
4. 手机网页发布文件，保持发送页在线。电脑首次预览时应显示「远程文件 · 网络访问」，手机端可看到访问节点，进入多选后仍能看到数量。退出多选后点击节点详情并从右上角关闭。另一部手机和电脑分别下载，检查直连和断线回退。电脑从「外部分享」再次打开同版本文件时应显示「已下载 · 本地文件」，手机端不新增节点。关闭最后一个发送页，确认条目撤下，已下载副本仍然保留。
5. 在 A 修改有效期，验证旧链接失效、新二维码可用。停止分享后，确认其他设备无法继续从 A 获取文件。

## 构建与升级回归

修改依赖选择逻辑时，分别用[已安装的 SDK 和 Riwo 源码](development.md#选择-riwo-依赖)构建、测试、打包并自检。指定源码应优先于 SDK，清空 `RIWO_SOURCE` 后应恢复查找 SDK。无效源码路径和缺少所需 SDK 都应在配置时给出错误。

验证 Windows 安装版升级时，在隔离系统中选择含中文和空格的安装路径。确认应用内更新只需批准系统权限，不弹出安装向导，原目录、卸载入口和额外文件均保留。取消授权后应保持原版本。直接启动安装包时应仍有安装向导。

安装版和便携版都要在分享开启时更新。记录所选网卡和网页地址，选择「自动重启」。新版首次启动后检查网卡选择，用手机扫描新二维码，确认能直接打开网页，旧链接已失效。再手动停止分享后更新一次，确认新版保持关闭。

单独验证从 Windows 便携版 `0.1.3` 升级的情况。连接两张网卡，选择第二张开启网页分享，从应用内启动更新。旧版退出时会停止分享并删除网卡记录。自动重启后应在原网卡上直接恢复分享，无需点击「开始分享」。确认新网页可访问，旧链接已失效。`updates` 测试还覆盖更新前已停止分享、两个地址同时使用原端口的情况，两者都应保持关闭。

保留同一用户已有的网卡选择记录（`share/lastAdapter` 和 `share/lastAddress`），重复上述升级。分别用原网卡和另一张网卡开启分享，重启后都应恢复更新前正在使用的网卡。若升级前手动停止分享，重启后只显示已选网卡，分享保持关闭。

验证便携版升级时，每个场景使用独立的上一版本副本。Linux 请直接解压 TGZ，核对 Riwo 动态库的相对链接与目标。

1. 使用完整候选包升级，检查重启、版本号和额外文件。分别验证「稍后手动重启」和「自动重启」。前者在收进托盘时继续分享，正常退出后才安装且不会自动打开。后者应在新版通过自检后打开一次。在手动模式下重新打开更新窗口并改选自动重启，确认只安装一次。
2. 保留旧版的 `translations/qt_zh_CN.qm`，分别移走或损坏候选包中的同名文件。更新助手应在写入前拒绝候选包，返回 6。核对旧目录的文件摘要，确认旧版可以重启。
3. 运行 `ctest --test-dir build -C Release -R "^updates$" --output-on-failure`。该用例还会模拟候选包通过[运行时自检](packaging.md#运行时自检)、替换后自检失败，验证已写入的文件被恢复、新增文件被移除。
