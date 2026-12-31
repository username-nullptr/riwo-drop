# 开发环境与构建

[首页](../README.md) · [架构](architecture.md) · [运行测试](testing.md) · [打包](packaging.md)

从包含 [CMakeLists.txt](../CMakeLists.txt) 的 RiwoDrop 根目录执行。示例使用 Ninja 和 Release 配置，统一把生成物放在 `build/`。Windows 和 Linux 各用自己的构建目录。

首次构建时，先[选择 Riwo 依赖](#选择-riwo-依赖)，再按 [Windows](#windows) 或 [Linux 与 WSL](#linux-与-wsl) 配置，最后[编译和验证](#编译和验证)。已有构建目录时，可以直接按[构建目标](#构建目标)或[界面与网页资源](#修改界面与翻译)定位改动。

只修改网页脚本时，装好 Node.js 后即可在根目录运行 `node --test test/receive_test.mjs`。这一步从源码加载网页，不依赖 Qt 或 Riwo。要让手机扫码看到变化，还要重新构建并运行桌面程序。

## 准备依赖

| 依赖 | 要准备的内容 |
| --- | --- |
| CMake 3.23 及以上、Ninja、C++20 编译器 | Windows 示例使用 VS 2022 x64，Linux 示例使用 GCC |
| Qt 6.5 及以上桌面 SDK | Quick、Quick Controls 2、Network、Widgets、Linguist Tools、Multimedia。运行桌面测试还需要 Test 和 WebSockets |
| OpenSSL 3.2 及以上、nghttp2 | 与目标架构匹配的开发头文件和库。UDP 加密发现需要 HPKE 和 X25519 |
| Riwo 动态库 | Core、System、Crypto、HTTP、WebSocket，包含文件系统监听，启用 TLS 和 HTTP/2 |
| Node.js（仅网页测试需要） | CMake 检测到 18.1 及以上版本才会注册 `mobile_receive`。测试还使用 `node:buffer` 的 `File`，建议用较新的 LTS 版本 |

预览和打包还需要 Qt PDF、SVG、Image Formats、Quick Basic、Layouts、Dialogs、Effects、Shapes、Multimedia 和平台插件。完整部署清单见 [QtRuntime.cmake](../cmake/QtRuntime.cmake)。示例的 Qt 路径使用 6.5.2，请换成本机 SDK。

### 离线文字识别

Windows 和 Linux x64 的独立构建默认使用 PP-OCRv5、混合精度权重和 ONNX Runtime CPU。运行时无需 Python、显卡或网络。识别和过滤的回归结果见[工具栏测试](ocr-toolbar.md)。

首次配置前，在构建机的 Python 3.9 至 3.12 虚拟环境中安装[权重转换依赖](../tools/ocr-requirements.txt)。可用 `-DPython3_EXECUTABLE=<解释器路径>` 指定该环境。

```sh
python -m pip install -r tools/ocr-requirements.txt
```

CMake 在配置阶段获取[运行库](../cmake/OcrDetection.cmake)和[模型](../cmake/OcrModels.cmake)，校验 SHA-256 并在本地转换识别权重。后续配置复用 `build/detect-cache`。离线构建可用 `-DRIWODROP_DETECT_CACHE=<缓存目录>` 指向已有缓存。准备好下列文件后无需再装 Python 或下载原始识别模型。

- 根目录放目标平台的 `onnxruntime-win-x64-1.22.0.zip` 或 `onnxruntime-linux-x64-1.22.0.tgz`，以及 `ch_PP-OCRv5_det_mobile.onnx`。
- `mixed/` 放 `ch_PP-OCRv5_rec_mobile.onnx`。在 `packed/` 中保留文件名前缀为 `latin_`、`korean_` 和 `eslav_` 的三个识别模型。

配置日志应显示 `RiwoDrop OCR: PP-OCRv5 CPU (compact)`。旧构建目录会保留原来的引擎和精度选项。要切换到正式默认值，在原配置命令中追加 `-U RIWODROP_BUNDLE_OCR -U RIWODROP_OCR_PADDLE -U RIWODROP_OCR_DETECTION -U RIWODROP_OCR_WEIGHTS`，或使用新构建目录。

开发时可以用 `-DRIWODROP_BUNDLE_OCR=OFF` 跳过内置引擎构建。此时「提取文字」使用 PATH 中的 Tesseract，识别范围取决于本机安装的语言数据。

在 Windows 或 Linux 上用 `-DRIWODROP_OCR_PADDLE=OFF` 可构建旧版内置 Tesseract，使用 `RIWODROP_OCR_CACHE` 指定旧版缓存。Windows 的[混合方案](ocr-optimization.md)另加 `-DRIWODROP_OCR_DETECTION=ON`。旧版所用的语言代码见 [languages.h](../src/ui/languages.h)。仓库中的 `vendor/LatinLight.traineddata` 源自 [tessdata_fast 4.1.0 的拉丁字母模型](https://github.com/tesseract-ocr/tessdata_fast/blob/4.1.0/script/Latin.traineddata)，保留重音字符识别能力。复现时在空目录用 `combine_tessdata -u Latin.traineddata LatinLight.` 解包，移出 `LatinLight.lstm-word-dawg`，再用 `combine_tessdata LatinLight.` 重组。

## 选择 Riwo 依赖

按手头已有的文件选择一种方式。下面的平台命令默认使用安装好的 SDK。

| 已有内容 | CMake 配置 | 日志中应看到 |
| --- | --- | --- |
| 安装前缀，包含头文件、动态库和 `RiwoConfig.cmake` | 把前缀加入 `CMAKE_PREFIX_PATH`。也可用 `Riwo_DIR` 指向配置文件所在目录 | `using installed Riwo` |
| 源码根目录，包含 `CMakeLists.txt` 和 `riwo.h` | 在平台配置命令末尾追加 `-DRIWO_SOURCE=/path/to/riwo`，可省去 SDK 前缀 | `building Riwo from` |

指定源码后，Riwo 会随应用一起编译。工程不会自动搜索相邻目录。如果工作区里有并列的 `apps/RiwoDrop/` 和 `riwo/`，可在 `apps/RiwoDrop/` 下给配置命令加 `-DRIWO_SOURCE=../../riwo`。由源码切回 SDK 时，传入 `-DRIWO_SOURCE=` 清空缓存值。更换编译器、架构或 Qt SDK 时建议换用新的构建目录。

### 从源码单独安装 Riwo

希望多个项目共用同一份 Riwo 时，可先单独安装。下例在 Linux 上安装到当前用户目录。选择联合构建时跳过这一步。

```sh
riwo="$HOME/.local/riwo"
cmake -S /path/to/riwo -B build-riwo -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DRIWO_BUILD_STATIC=OFF -DRIWO_OPENSSL_SUPPORT=ON \
  -DRIWO_BUILD_HTTP=ON -DRIWO_HTTP2_SUPPORT=ON -DRIWO_BUILD_WEBSOCKET=ON
cmake --build build-riwo --parallel 4
cmake --install build-riwo --prefix "$riwo"
```

## Windows

打开 VS 2022 x64 开发者 PowerShell。把 `$deps` 指向包含 OpenSSL 和 nghttp2 的安装前缀。Qt、第三方库和编译器需使用相同架构。

```powershell
$qt = "C:/Qt/6.5.2/msvc2019_64"
$deps = "C:/vcpkg/installed/x64-windows"
$riwo = "$HOME/.local/riwo"
$env:PATH = "$qt/bin;$deps/bin;$env:PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt;$deps;$riwo" "-DOPENSSL_ROOT_DIR=$deps"
```

如果直接使用 Riwo 源码，可将最后一行换成下面这条命令。将 `C:/src/riwo` 换成本机路径。

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt;$deps" "-DOPENSSL_ROOT_DIR=$deps" "-DRIWO_OPENSSL_INSTALL_PREFIX=$deps" "-DRIWO_SOURCE=C:/src/riwo"
```

完成[编译和验证](#编译和验证)后在当前终端运行 `.\build\RiwoDrop.exe`。开发版从 PATH 加载 Qt。使用 Visual Studio 等多配置生成器时，可执行文件通常在 `build/Release/`。

## Linux 与 WSL

使用 Linux 版 Qt，准备 OpenGL、XKB、图形平台和音频依赖。WSL 建议将构建目录放在 Linux 文件系统中。打开窗口需要可用的图形会话，离屏测试可在无桌面环境运行。

```sh
qt=/opt/qt/6.5.2
riwo="$HOME/.local/riwo"
"$qt/bin/qmake" -query QT_VERSION
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$qt;$riwo"
```

联合构建时将最后一行换成 `-DCMAKE_PREFIX_PATH="$qt" -DRIWO_SOURCE=/path/to/riwo`。构建后运行 `./build/RiwoDrop`。

发布 Linux x86-64 包前，请使用 [Ubuntu 18.04 构建环境](linux-1804.md)。仅为当前系统生成开发包时可在配置阶段加 `-DRIWODROP_UBUNTU_1804=OFF`，此时使用系统运行库，跳过 2.27 兼容性检查。

## 编译和验证

```sh
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release -N
ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
```

只编译程序可加 `--target RiwoDrop`。若配置时传入 `-DRIWODROP_TESTS=OFF`，不会生成测试目标。只编译特定目标时，CTest 仍会列出已注册但尚未编译的测试。按[改动范围](testing.md#按改动选择测试)选择要运行的用例。缺少用例、字体或回环地址连接失败时，查看[测试环境](testing.md#测试环境)。

首次配置前若需要安装程序，请准备对应打包工具。版本号、更新源、签名公钥和 WebP 插件参数见[打包指南](packaging.md)。

## 构建目标

源码按功能分目录，编译边界由 [CMakeLists.txt](../CMakeLists.txt) 决定。跨目录引用头文件时以 `src/` 为起点，例如 `#include "downloads/downloads.h"`。同目录头文件可直接使用文件名。

| 目标 | 编译内容 | 依赖关系 |
| --- | --- | --- |
| `drop` 静态库 | 文件扫描与清单、分享服务与读者跟踪、会话证书、限速、二维码、网页组装和内嵌资源 | 链接 Riwo、OpenSSL 和 Qt Core、Gui。`relay_test` 直接链接此库 |
| `drop_ui` 静态库 | 控制器与实例检查、设备发现与 HTTP 客户端、下载、预览、截图、更新检查、绘制、QML 和翻译 | 链接 `drop` 和 Qt Quick、Quick Controls 2、Network、Multimedia |
| `RiwoDrop` | [程序入口](../src/main.cpp)、[托盘菜单](../src/app/traymenu.cpp)及 Windows 图标资源 | 链接 `drop_ui` 和 Qt Widgets 等。Windows 和 Linux 构建时还会生成更新助手 |
| `RiwoUpdater` | [更新助手](../src/updates/updater.cpp)和[文件替换](../src/updates/updatefiles.cpp) | 独立进程，使用 Qt Core，Windows 另链接系统库 |

例如，`src/network/` 中的证书和限速属于 `drop`，发现与 HTTP 客户端属于 `drop_ui`。新增实现文件时，先看哪个目标需要它。涉及程序运行时的对象关系，参见[架构与数据流](architecture.md)。

## 修改界面与翻译

### 桌面资源

主窗口从 [Main.qml](../src/qml/Main.qml) 加载，重复启动提示从 [Startup.qml](../src/qml/Startup.qml) 加载。两者的 [QML 上下文](architecture.md#启动与桌面界面)不同。窗口框架和拖放横幅放在 [window/](../src/qml/window/)，列表和分享面板放在 [sharing/](../src/qml/sharing/)。[settings/](../src/qml/settings/)、[preview/](../src/qml/preview/) 和 [capture/](../src/qml/capture/) 分别维护设置、预览和截图组件。

新增 QML 文件后，加入 `drop_qml`。它同时用于 `desktop` 资源和翻译提取，资源路径相对于 `src/`，例如 `qrc:/qml/preview/VideoPreview.qml`。共用控件在 [controls/qmldir](../src/qml/controls/qmldir) 注册，其他目录使用相对路径导入。新增 Qt 模块时，同时检查构建依赖和[部署清单](../cmake/QtRuntime.cmake)。

### 网页资源

[receiverPage()](../src/web/receiverpage.cpp) 将脚本嵌入 [receive.html](../src/web/receive.html) 并缓存静态模板。新增脚本时按以下顺序检查。

1. 在 HTML 中按脚本的执行顺序插入占位注释。例如，`browser-preview.js` 对应 `/*browser-preview*/`。
2. 将脚本加入 `receiverFiles()` 和 CMake 的 `receiver` 资源清单。检查 [fixture.mjs](../test/receive/fixture.mjs) 的替换规则能匹配新注释。
3. 运行[网页测试](testing.md#网页测试)，再构建 `RiwoDrop`。从菜单退出旧进程，启动新程序后点「打开网页版」验证。打包时会[比对内嵌资源与源码](packaging.md#运行时自检)。

[structured-preview.js](../src/web/structured-preview.js) 也由 [PreviewSheet.qml](../src/qml/preview/PreviewSheet.qml) 导入，并由 [previewrender.cpp](../src/preview/previewrender.cpp) 加载。修改它时，同时运行 `preview_formats` 和 `mobile_receive`。

### 翻译

简体中文是源语言。QML 使用 `qsTr()`，C++ 使用 Qt 翻译接口。新 C++ 文件包含翻译文案时，检查 `qt_add_translations` 的 `SOURCES` 列表。执行 `cmake --build build --target update_translations`，用 Qt Linguist 编辑 [TS 文件](../translations/)。重新构建后运行 `languages` 和 `instance`，分别检查主窗口和重复启动提示。

### 界面交互规则

**除特殊情况外，桌面 UI 统一使用 QML 描述。** 窗口内容、布局、按钮、下拉框、弹窗、主题和过渡动画都放在 QML 中。C++ 负责数据、业务逻辑、系统接口和像素绘制。需要系统原生对话框、平台专用能力或自定义高性能绘制时，可以使用原生接口，并在实现处说明原因。

截图工具栏、文字编辑和识别面板见 [Capture.qml](../src/qml/capture/Capture.qml)，钉图交互见 [PinnedPicture.qml](../src/qml/capture/PinnedPicture.qml)。[CaptureOverlay](../src/capture/captureoverlay.cpp) 负责抓图后的选区计算、标注绘制与导出。新下拉框复用 [AppComboBox](../src/qml/controls/AppComboBox.qml)，设置页语言和截图字号使用同一组件。

- **按钮**优先复用 [AppButton](../src/qml/controls/AppButton.qml) 和 [AppSwitch](../src/qml/controls/AppSwitch.qml)。自定义控件在根节点使用 `Theme.ButtonCursor {}`。整块点击区域随启用状态切换光标。纯图标按钮提供提示和可访问名称。
- **共享保护**按钮在文案前放圆形感叹号。蓝色 `notice` 用于打开或下载新版本，橙色 `warning` 用于确认分享、重新加载或中断访问，红色 `danger` 用于强制保存、覆盖、丢弃草稿和删除副本。多次确认按实际后果保留最高风险级别。取消、自动编号和访问节点计数仍用常规样式。
- **保护按钮配色**在[每套主题](../src/ui/themes.h)中分别定义三级底色和前景色。[共享调色板](../src/app/controller.cpp)统一生成悬停色和边框色，桌面用 `AppButton.kind` 选取，网页用 `data-protection` 选取。禁用时改用当前主题的中性色。新增主题时按[界面截图与对比度检查](testing.md#界面截图)复核。
- **滚动**优先使用 [DesktopList](../src/qml/controls/DesktopList.qml) 或 [DesktopScrollView](../src/qml/controls/DesktopScrollView.qml)。自定义视图接入 [ScrollInput](../src/qml/controls/ScrollInput.qml) 和 [OverlayScrollBar](../src/qml/controls/OverlayScrollBar.qml)。手指可滑动，鼠标和触控板按输入直接滚动并打断惯性。鼠标拖动文字可选取，拖动空白不滚动。固定标签栏保留键盘导航。
- **表格**将选中、编辑单元格和保存文件分开。输入法确认候选词时不要提前提交。切换原文与表格要保留草稿。外部分享和已下载副本保持只读。
- **文件行**为访问节点和复制按钮预留固定列宽，文本与操作区至少间隔 14 个逻辑像素。长路径从中间省略。桌面列表和预览共用 [ReaderButton](../src/qml/controls/ReaderButton.qml)，节点图标和数字无底色，归零时一起隐藏。
- **平台差异**优先使用 Qt 和 Riwo 的跨平台接口。涉及系统 API 或图形设备时，将平台依赖限制在对应构建分支，并保留通用路径。视频相关改动需分别验证[纹理共享与回退](testing.md#windows-视频纹理共享)。
