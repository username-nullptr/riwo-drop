# 开发环境与构建

[项目首页](../README.md) · [代码结构](architecture.md) · [测试](testing.md) · [打包](packaging.md)

## 选择 Riwo 依赖

以下命令从包含 [CMakeLists.txt](../CMakeLists.txt) 的 RiwoDrop 仓库根目录执行。RiwoDrop 可以放在任意目录。Windows 和 Linux 使用各自的构建目录和对应平台的 SDK。

- **应用开发与发布**　默认通过 `find_package(Riwo CONFIG REQUIRED ...)` 查找[已安装的 Riwo](#使用已安装的-riwo)。找不到包时配置会停止，不会尝试搜索相邻源码目录。
- **联合开发**　显式设置 [`RIWO_SOURCE`](#联合开发) 后，CMake 直接编译指定的 Riwo 源码。即使已安装 SDK，也优先使用这份源码。

**旧构建目录迁移**　早期的 CMake 缓存可能已保存了默认源码路径。建议使用新的构建目录。若要复用原目录，在重新配置时加上 `-DRIWO_SOURCE=` 清空缓存的源码路径，并提供 SDK 前缀。配置输出中的 `using installed Riwo` 或 `building Riwo from` 会显示实际选中的位置。

## 依赖

| 组件 | 用途和选择 |
| --- | --- |
| CMake 3.23 及以上、C++20 编译器 | 示例使用 Ninja。Windows 使用 VS 2022 x64，Linux 使用 GCC |
| Qt 6.5 及以上桌面 SDK | 1.0 已用 Qt **6.5.2** 验证。需要 Quick、Quick Controls 2、Network、WebSockets、Widgets、Linguist Tools、Multimedia，运行测试还需要 Qt Test |
| Qt 运行组件 | 需要 Qt Quick Basic、Layouts、Dialogs、Effects、Shapes、Qt Multimedia、SVG、Qt PDF、Qt Image Formats（WebP、TIFF）、平台插件和翻译。打包使用 [Qt 运行库清单](../cmake/QtRuntime.cmake)，旧版 SDK 请查看 [WebP 插件重建说明](packaging.md#webp-插件) |
| OpenSSL 3 和 nghttp2 | 需要开发头文件和链接库。Riwo 构建启用 TLS 和 HTTP/2 |
| Node.js 18.1 及以上 | 用于网页测试。在首次配置之前加入 PATH，否则 CTest 会少一项 |
| Riwo | 需要 Core、System、Crypto、HTTP 和 WebSocket 动态库，包含 `filesystem_watcher`，启用 OpenSSL 与 HTTP/2 |

Qt 版本满足 CMake 的最低要求后，仍需验证运行时插件和行为。已知的版本差异见[测试记录](testing.md#版本验证记录)。

## 使用已安装的 Riwo

如果 `RiwoConfig.cmake` 已在 CMake 的搜索路径中，只需按平台配置 Qt 和其他依赖。自定义安装位置可选以下任一方式。

| 参数 | 指向位置 | 示例 |
| --- | --- | --- |
| `CMAKE_PREFIX_PATH` | 安装前缀，可与 Qt 等其他前缀一起传入 | `"-DCMAKE_PREFIX_PATH=/opt/qt/6.5.2;/opt/riwo"` |
| `Riwo_DIR` | 直接存放 `RiwoConfig.cmake` 的目录 | `-DRiwo_DIR=/opt/riwo/lib/cmake/Riwo` |

若只有 Riwo 源码，可以先将它独立构建并安装到用户目录。以下示例使用 Linux。请将 `/path/to/riwo` 换成实际源码路径。Windows 可使用相同的构建选项，并按下节提供 OpenSSL 和 nghttp2 的搜索前缀。

```sh
riwo="$HOME/.local/riwo"
cmake -S /path/to/riwo -B build-riwo -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DRIWO_BUILD_STATIC=OFF -DRIWO_OPENSSL_SUPPORT=ON \
  -DRIWO_BUILD_HTTP=ON -DRIWO_HTTP2_SUPPORT=ON -DRIWO_BUILD_WEBSOCKET=ON
cmake --build build-riwo --parallel 4
cmake --install build-riwo --prefix "$riwo"
```

## Windows

在 **VS 2022 x64 开发者 PowerShell** 中执行。将 `$qt`、`$ssl` 和 `$riwo` 改成本机的 Qt、第三方依赖和 Riwo 安装前缀。示例从同一 vcpkg 前缀读取 OpenSSL 和 nghttp2。需要 EXE 安装包时，先确保 `makensis` 在 PATH 中。

```powershell
$qt = "C:/opt/professional/Qt/Qt6_install/6.5.2/msvc2019_64"
$ssl = "$env:VCPKG_ROOT/installed/x64-windows-vs2022"
$riwo = "$HOME/.local/riwo"
$env:PATH = "$qt/bin;$ssl/bin;$env:PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt;$ssl;$riwo" "-DOPENSSL_ROOT_DIR=$ssl"
cmake --build build --parallel 4
ctest --test-dir build -C Release --output-on-failure
```

构建后可运行 `./build/RiwoDrop.exe`。开发环境从 PATH 加载 Qt，构建目标 `riwo_runtime` 把 Riwo 和找到的第三方 DLL 复制到程序和测试所在目录。若希望移到其他电脑，请使用[打包后的完整目录](packaging.md)。

使用 Visual Studio 等多配置生成器时，构建命令加上 `--config Release`，运行 CTest 时保留 `-C Release`。可执行文件通常在 `build/Release/`。

## Linux 与 WSL

推荐在 Linux 文件系统中构建。下面使用安装在 `/opt/qt/6.5.2` 的桌面 SDK。示例沿用上面的 Riwo 安装前缀，请按实际位置调整 `qt` 和 `riwo`。准备好系统的编译器、Ninja、OpenSSL、nghttp2、OpenGL、XKB 和图形平台依赖。要生成 DEB，配置前应能运行 `dpkg-shlibdeps`。

```sh
qt=/opt/qt/6.5.2
riwo="$HOME/.local/riwo"
"$qt/bin/qmake" -query QT_VERSION
"$qt/bin/qt-cmake" -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$riwo"
cmake --build build --parallel 4
ctest --test-dir build -C Release --output-on-failure
```

图形会话中可运行 `./build/RiwoDrop`。若使用 WSLg，先确认显示服务可用。无桌面环境也能执行离屏测试。启用系统代理或使用精简字体环境时，先查看[回环地址和字体设置](testing.md#测试环境)。

也可用普通 CMake 指向同一 SDK。

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt;$riwo"
```

切换 Qt SDK、编译器或生成器时，改用新的构建目录，避免沿用旧的 CMake 缓存。

## 联合开发

`RIWO_SOURCE` 应指向含 `CMakeLists.txt` 和 `riwo.h` 的 Riwo 源码根目录。CMake 通过 `add_subdirectory` 直接构建所需的动态库，无需预先安装 Riwo。以下示例使用单独的 `build-joint` 目录，与默认的 `build` 分开。

**Windows**　沿用上文的 `$qt`、`$ssl` 和 PATH 设置。

```powershell
cmake -S . -B build-joint -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$qt;$ssl" "-DOPENSSL_ROOT_DIR=$ssl" "-DRIWO_OPENSSL_INSTALL_PREFIX=$ssl" "-DRIWO_SOURCE=C:/src/riwo"
```

**Linux 与 WSL**

```sh
/opt/qt/6.5.2/bin/qt-cmake -S . -B build-joint -G Ninja -DCMAKE_BUILD_TYPE=Release -DRIWO_SOURCE=/path/to/riwo
```

根据系统执行上面一条配置命令，再执行以下命令。测试、安装和打包时都使用同一个构建目录。

```sh
cmake --build build-joint --config Release --parallel 4
ctest --test-dir build-joint -C Release --output-on-failure
```

## 构建选项

| CMake 参数 | 默认值 | 何时调整 |
| --- | --- | --- |
| `RIWO_SOURCE` | 空，查找已安装的 Riwo | 联合开发时传入源码根目录 |
| `RIWODROP_TESTS` | `ON` | 仅构建程序且不需要 Qt Test 时关闭 |
| `RIWODROP_GITEE_REPO` | `jin-xiaoqiang/riwo-drop` | 主发行仓库，留空禁用 |
| `RIWODROP_GITHUB_REPO` | `username-nullptr/riwo-drop` | 备用发行仓库，留空禁用 |
| `RIWODROP_UPDATE_KEY` | 空 | 配置受信任的 Ed25519 公钥后，客户端将强制[验证更新签名](packaging.md#发布更新) |

单独构建应用可运行 `cmake --build build --config Release --target RiwoDrop`。完整测试前应先构建所有目标。

## 跨平台与硬件加速

文件读写、网络和多媒体优先使用 Qt、Riwo 或 C++ 标准库的跨平台接口。调用系统 API 时，用平台条件隔离头文件、初始化和资源释放，并在 CMake 的对应平台分支链接系统库。

启用硬件加速前，检查当前窗口的渲染器和设备是否可用。保留通用路径，避免强制修改整个应用的渲染后端。修改后分别验证加速和回退路径，参考[视频纹理共享测试](testing.md#windows-视频纹理共享)。

## 界面交互规则

新增控件或修改桌面、网页界面时，遵循以下规则，并按[交互回归清单](testing.md#界面交互回归)验证。

### 按钮与指针

- 按钮可用时，整个点击区域都显示手形光标，包括图标、文字和内边距。禁用后恢复默认光标。鼠标停在原处时，光标也应随可用状态变化。标签、菜单项、开关、复选框和窗口控制按钮遵循同一规则。
- 桌面优先复用 `AppButton` 和 `AppSwitch`。自定义按钮在控件根节点加入 [`Theme.ButtonCursor {}`](../src/qml/Theme.qml)，不要让覆盖层拦截点击或覆盖光标。网页用 `cursor: pointer`，禁用时用 `cursor: default`。纯图标按钮须有悬停提示和可访问名称。

### 滚动与触摸

- 桌面默认关闭触摸滑动。只有实际触摸屏上的手指接触才能启用滑动和惯性。触控板按鼠标和滚轮处理。鼠标按下、拖动滚动条或滚动滚轮时立即停止已有惯性。滚轮按每次输入的位移直接滚动，忽略 `Qt::ScrollMomentum`，不叠加平滑动画。
- 列表和滚动面板优先用 `DesktopList`、`DesktopScrollView`。直接使用 `Flickable`、`TableView` 等时接入 [ScrollInput](../src/qml/ScrollInput.qml) 和 `OverlayScrollBar`。固定标签栏关闭内部列表的滚动，同时显式设置 `keyNavigationEnabled: true` 保留方向键导航。输入来源由 [Controller](../src/controller.cpp) 统一判断。
- 鼠标拖动文字可选取内容，拖动列表或表格空白处不滑动。放大的图片允许拖动，松手即停。网页对滚轮直接应用位移，嵌套区域优先滚动指针所在的内容，保留浏览器原生触屏操作和缩放。

### 文本与表格

- 自己分享的文本打开即可编辑。JSON 等无需渲染的代码在同一视图高亮和编辑。外部分享和已下载副本保持只读。
- 自己分享的 CSV、TSV 默认显示表格，表头与数据单元格规则一致。单击只选中，双击或选中后按 `F2` 才进入编辑。编辑时按主键盘或小键盘的 `Enter` 结束编辑，保留当前选中单元格。移开焦点也结束编辑。
- `Alt+Enter` 在单元格内换行，有选区时替换选区。输入法正在组字时先让输入法处理回车。结束单元格编辑只更新草稿，切换表格和原文保留修改。点击「保存」或按 `Ctrl+S` 才提交文件。

### 文件列表与读取端

- 桌面「本机分享」为读取端和复制按钮保留固定列宽。控件隐藏时仍保留位置。文件名、便签和路径在操作区前至少留出 14 个逻辑像素，长路径从中间省略，悬停可查看完整路径。窄窗口和不同文件类型混排时各行操作列仍须对齐。
- 本机分享列表和预览共用读取端状态。数量大于零时显示眼睛图标和数字，悬停说明含义，点击显示 IP 等详情。归零后一起隐藏图标和数字，不改变桌面列表路径可用宽度。

## 修改界面与翻译

- 桌面入口是 [Main.qml](../src/qml/Main.qml)。新增 QML 文件时，同步检查 [CMake 的资源清单](../CMakeLists.txt)。新引入的 Qt 模块也要检查[部署清单](../cmake/QtRuntime.cmake)。
- 简体中文是源语言。QML 使用 `qsTr()`，C++ 使用 Qt 翻译接口。更新可翻译文本后先运行下面的命令，再用 Qt Linguist 编辑 [TS 文件](../translations/)。
- 构建会把 TS 编译成 QM 并嵌入应用。切换语言时重新加载翻译并调用 `retranslate()`。系统文件选择器遵循系统语言。
- [网页客户端](../src/receive.html) 作为资源嵌入。修改它后可先单独运行网页测试，再重新构建桌面程序验证内嵌版本。

```sh
cmake --build build --target update_translations
```

完成修改后，依据[测试清单](testing.md)选择回归项。需要交付时，按[安装与打包](packaging.md)验证独立运行环境。
