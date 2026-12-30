# 开发环境与构建

[首页](../README.md) · [架构](architecture.md) · [运行测试](testing.md) · [打包](packaging.md)

从包含 [CMakeLists.txt](../CMakeLists.txt) 的 RiwoDrop 根目录执行。示例使用 Ninja 和 Release 配置，统一把生成物放在 `build/`。Windows 和 Linux 各用自己的构建目录。

## 准备依赖

| 依赖 | 要准备的内容 |
| --- | --- |
| CMake 3.23 及以上、Ninja、C++20 编译器 | Windows 示例使用 VS 2022 x64，Linux 示例使用 GCC |
| Qt 6.5 及以上桌面 SDK | Quick、Quick Controls 2、Network、Widgets、Linguist Tools、Multimedia。运行桌面测试还需要 Test 和 WebSockets |
| OpenSSL 3.2 及以上、nghttp2 | 与目标架构匹配的开发头文件和库。UDP 加密发现需要 HPKE 和 X25519 |
| Riwo 动态库 | Core、System、Crypto、HTTP、WebSocket，包含文件系统监听，启用 TLS 和 HTTP/2 |
| Node.js 18.1 及以上 | 在配置 CMake 前放入 PATH，以注册网页测试 `mobile_receive` |

预览和打包还需要 Qt PDF、SVG、Image Formats、Quick Basic、Layouts、Dialogs、Effects、Shapes、Multimedia 和平台插件。完整部署清单见 [QtRuntime.cmake](../cmake/QtRuntime.cmake)。示例的 Qt 路径使用 6.5.2，请换成本机 SDK。

### 离线文字识别

Windows 和 Linux 默认构建独立的 Tesseract 和 Leptonica，首次构建会从 GitHub 获取固定版本的源代码和 12 个语言模型，并校验 SHA-256。后续构建复用 `build/ocr-cache`。离线构建可预先复制此目录，用 `-DRIWODROP_OCR_CACHE=<缓存目录>` 指定路径。所需文件名和校验值见 [Ocr.cmake](../cmake/Ocr.cmake) 和 [OcrData.cmake](../cmake/OcrData.cmake)。

开发时可以用 `-DRIWODROP_BUNDLE_OCR=OFF` 跳过内置引擎构建。此时「提取文字」使用 PATH 中的 Tesseract，识别范围取决于本机安装的语言数据。

应用支持的语言与模型代码在 [languages.h](../src/ui/languages.h) 中维护。新增语言时，同步更新模型校验表、许可说明和 `ocr_bundled` 样图。仓库中的 `vendor/LatinLight.traineddata` 源自 [tessdata_fast 4.1.0 的拉丁字母模型](https://github.com/tesseract-ocr/tessdata_fast/blob/4.1.0/script/Latin.traineddata)，保留重音字符识别能力。复现时在空目录用 `combine_tessdata -u Latin.traineddata LatinLight.` 解包，移出 `LatinLight.lstm-word-dawg`，再用 `combine_tessdata LatinLight.` 重组。

## 选择 Riwo 依赖

按手头已有的文件选择一种方式。下面的平台命令默认使用安装好的 SDK。

| 已有内容 | CMake 配置 | 日志中应看到 |
| --- | --- | --- |
| 安装前缀，包含头文件、动态库和 `RiwoConfig.cmake` | 把前缀加入 `CMAKE_PREFIX_PATH`。也可用 `Riwo_DIR` 指向配置文件所在目录 | `using installed Riwo` |
| 源码根目录，包含 `CMakeLists.txt` 和 `riwo.h` | 在平台配置命令末尾追加 `-DRIWO_SOURCE=/path/to/riwo`，可省去 SDK 前缀 | `building Riwo from` |

指定源码后，Riwo 会随应用一起编译。工程不会自动搜索相邻目录。由源码切回 SDK 时，传入 `-DRIWO_SOURCE=` 清空缓存值。更换编译器、架构或 Qt SDK 时建议换用新的构建目录。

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

构建后在当前终端运行 `.\build\RiwoDrop.exe`。开发版从 PATH 加载 Qt。使用 Visual Studio 等多配置生成器时，可执行文件通常在 `build/Release/`。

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

只编译程序可加 `--target RiwoDrop`。若配置时传入 `-DRIWODROP_TESTS=OFF`，不会生成测试目标。缺少用例、字体或回环地址连接失败时，查看[测试环境](testing.md#测试环境)。

首次配置前若需要安装程序，请准备对应打包工具。版本号、更新源、签名公钥和 WebP 插件参数见[打包指南](packaging.md)。

## 修改界面与翻译

C++ 入口在 [main.cpp](../src/main.cpp)。跨目录引用头文件时以 `src/` 为起点，例如 `#include "downloads/downloads.h"`。同目录头文件可直接使用文件名。

| 目录 | 内容 |
| --- | --- |
| `app/`、`ui/` | 应用控制、单实例、托盘、平台资源，以及主题、语言和绘制 |
| `files/`、`network/`、`share/` | 文件识别与清单字段、局域网发现与网络配置、分享会话和访问记录 |
| `downloads/`、`preview/`、`capture/`、`updates/` | 下载、预览、截图与文字识别、应用更新 |
| `web/` | 网页模板、浏览器脚本、共享解析脚本和页面组装代码 |
| `qml/` | 主窗口入口，按 controls、window、sharing、settings、preview 和 capture 划分组件 |

桌面入口为 [Main.qml](../src/qml/Main.qml)。新增 QML 文件后更新 `drop_qml` 资源清单。共用控件在 [controls/qmldir](../src/qml/controls/qmldir) 注册，其他目录使用相对路径导入。新增 Qt 模块时，同时检查构建依赖和打包清单。网页入口为 [receive.html](../src/web/receive.html)。页面通过同名注释位置内嵌脚本，以便手机离线加载。新增脚本时同步更新页面、[receiverFiles()](../src/web/receiverpage.cpp) 和 CMake 的 `receiver` 资源清单。修改后可先用 `node --test test/receive_test.mjs` 验证脚本，再重新编译应用以更新内嵌页面。

简体中文是源语言。QML 使用 `qsTr()`，C++ 使用 Qt 翻译接口。更新文案后执行 `cmake --build build --target update_translations`，用 Qt Linguist 编辑 [TS 文件](../translations/)，重新构建后切换语言检查布局。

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
