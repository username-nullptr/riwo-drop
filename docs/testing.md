# 测试与验证

[项目首页](../README.md) · [构建配置](development.md) · [发布前检查](packaging.md#发布前检查) · [排错](troubleshooting.md)

## 运行测试

从仓库根目录执行。先按[构建指南](development.md)配置 `build`，保留默认的 `RIWODROP_TESTS=ON`。如需复现 1.0 的验证环境，请先查看[平台设置](#测试环境)。

```sh
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release -N
ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
```

第一条 CTest 命令只列出测试。完整配置下 Windows 有 22 项，Linux 有 21 项，均包含 1 项网页测试。若缺少网页测试，检查配置时能否找到 Node.js 18.1 或更高版本，重新配置后再看列表。

缩小排查范围时，可分别运行下面的命令。只复测失败项之前要保留上一次 CTest 的测试目录。

```sh
ctest --test-dir build -C Release -R "^(nearby|catalog|download)$" --output-on-failure
ctest --test-dir build -C Release --rerun-failed -j 1 --output-on-failure
node --test test/receive_test.mjs
```

需要保存机器可读的结果时，为完整的 CTest 命令加上 `--output-junit results.xml`。控制台输出和 `build/Testing/Temporary/LastTest.log` 适合排查具体失败步骤。

## 验证 Riwo 依赖选择

修改 CMake 依赖或打包规则时，在 Windows 和 Linux 分别验证以下场景。配置命令见[开发指南](development.md#选择-riwo-依赖)。

| 场景 | 预期结果 |
| --- | --- |
| 新构建目录，SDK 可见，未设置 `RIWO_SOURCE` | 配置日志显示 `using installed Riwo` 和 SDK 所在目录，缓存中的 `RIWO_SOURCE` 为空 |
| SDK 可见，同时传入有效的 `RIWO_SOURCE` | 配置日志显示 `building Riwo from` 和所选源码目录 |
| 同一构建目录重新配置，传入 `-DRIWO_SOURCE=` | 清空缓存的源码路径，恢复查找已安装的 SDK |
| 没有可用的 Riwo 包，也未指定源码 | 配置失败，CMake 提示查找 `RiwoConfig.cmake`，即使附近存在源码也不自动切换 |
| 将 `RIWO_SOURCE` 指向安装前缀或无效目录 | 配置失败，提示需要 Riwo 源码根目录 |

对安装版和源码版分别运行完整的 CTest 和 [CPack](packaging.md#生成发布包)。解压后验证程序能从包内加载 Core、System、Crypto、HTTP、WebSocket 动态库，避免依赖本机 SDK 的运行路径。

## 测试环境

### Windows

测试使用 Qt 离屏平台。运行 CTest 的终端应能从 PATH 找到 Qt 和第三方 DLL。对于字体占位符、菜单或布局失败，可明确指定系统字体目录。

```powershell
$env:QT_QPA_FONTDIR = "$env:WINDIR/Fonts"
ctest --test-dir build -C Release -j 2 --output-on-failure --no-tests=error
```

### Linux 与 WSL

设备发现和下载测试会用到多个回环地址。若环境中有代理，以下命令在子 shell 中补充本机直连列表，退出子 shell 后保留原来的代理设置。Qt 6.5.2 的 Linux 视频测试使用 FFmpeg 后端。

```sh
(
  local_hosts=localhost,127.0.0.1,127.0.0.2,127.0.0.3,127.0.0.4,127.0.0.5,127.0.0.6,127.0.0.7,127.0.0.8,::1
  export no_proxy="$local_hosts${no_proxy:+,$no_proxy}"
  export NO_PROXY="$local_hosts${NO_PROXY:+,$NO_PROXY}"
  export QT_MEDIA_BACKEND=ffmpeg
  ctest --test-dir build -C Release -j 3 --output-on-failure --no-tests=error
)
```

布局测试会实际测量文字宽度。先用 `fc-match sans` 确认系统默认字体并运行原始测试，再用 Ubuntu 字体复测。两次都应通过 `selection`，包括最小窗口宽度下俄语按钮右侧至少 100 像素的插画留白。下面的配置只写入独立测试目录，请在第二轮测试时放在上面子 shell 内的 `ctest` 命令之前。

```sh
XDG_CONFIG_HOME=$(mktemp -d) || exit 1
export XDG_CONFIG_HOME
mkdir -p "$XDG_CONFIG_HOME/fontconfig"
cat > "$XDG_CONFIG_HOME/fontconfig/fonts.conf" <<'EOF'
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <alias binding="strong">
    <family>sans-serif</family>
    <prefer><family>Ubuntu</family><family>Noto Sans</family></prefer>
  </alias>
</fontconfig>
EOF
fc-match sans
```

### 界面截图

设置 `RIWODROP_SHOTS=1` 后运行相关测试，截图写入测试工作目录。以下示例只运行托盘测试。测试代码按环境变量是否存在判断，关闭时请移除变量。

```powershell
$env:RIWODROP_SHOTS = "1"
ctest --test-dir build -C Release -R "^tray$" --output-on-failure
Remove-Item Env:RIWODROP_SHOTS
```

```sh
RIWODROP_SHOTS=1 ctest --test-dir build -C Release -R '^tray$' --output-on-failure
```

### Windows 视频纹理共享

常规 `video` 测试使用软件渲染。Windows 的 `video` 测试使用 FFmpeg，`video_windows` 使用备用的 Windows 原生后端。以下命令在 D3D11 和 OpenGL 环境中检查本地、网络与已下载视频。`RIWODROP_TEST_TEXTURES` 设为 `1` 要求共享纹理，设为 `0` 要求普通帧。测试只验证传帧方式，不能确定硬件解码器是否启用。

```powershell
cmake -E env --unset=QT_QUICK_BACKEND --unset=QT_MEDIA_BACKEND QSG_RHI_BACKEND=d3d11 RIWODROP_TEST_TEXTURES=1 `
    ./build/window_test.exe -platform windows --video (Resolve-Path test/colors.mp4).Path
cmake -E env --unset=QT_QUICK_BACKEND QT_MEDIA_BACKEND=windows QSG_RHI_BACKEND=d3d11 RIWODROP_TEST_TEXTURES=1 `
    ./build/window_test.exe -platform windows --video (Resolve-Path test/colors.mp4).Path
cmake -E env --unset=QT_QUICK_BACKEND QT_MEDIA_BACKEND=windows QSG_RHI_BACKEND=opengl RIWODROP_TEST_TEXTURES=0 `
    ./build/window_test.exe -platform windows --video (Resolve-Path test/colors.mp4).Path
```

## 测试清单

测试名与 [CMake 注册项](../CMakeLists.txt) 一致。大部分窗口用例由 [window_test.cpp](../test/window_test.cpp) 按参数分组执行。

| 改动区域 | CTest 名称 | 主要验证内容 |
| --- | --- | --- |
| [传输服务](../test/relay_test.cpp) | `relay` | 直读文件、变更后拒绝旧 GET 和 HEAD、同路径重建后的确认、读取端去重和信息隔离、范围请求、网页所有权、重复保存、撤销和过期 |
| [设备发现](../test/nearby_test.cpp) | `nearby` | 多个回环地址、独立端口、来源区分、HTTP 版本切换和网卡变化 |
| [清单](../test/catalog_test.cpp) | `catalog` | 请求次数、版本乱序、并发刷新、失败恢复和离线清理 |
| [后台下载](../test/download_test.cpp) | `download` | 多分片下载中立即暂停再继续、WS 和 WSS 直连及断线续传、HTTP/2 转发、错误区间、传输途中等长改写、旧分片过期、另存为、历史恢复、外部删除、修改后保护及重新下载自动编号 |
| [软件更新](../test/update_test.cpp) | `updates`、`about` | 定时轮询、运行中发布新版本、失败后恢复、手动与自动检查重叠、正式版与预览版、更新设置、主备切换、跳过版本、下载进度与速度、分享中的安装入口、重定向、摘要和签名校验、文件回滚及更新界面 |
| [网页](../test/receive_test.mjs) | `mobile_receive` | 二维码、按需分享、传输速度、直连回退、重复刷新与撤销、33 MiB 文件内容变更、提交前版本变化、换版停播、读取端详情、分页与页面恢复 |
| [进程单例](../test/instance_test.cpp) | `instance` | 重复启动时唤起主进程、转交文件路径、退出后重新启动 |
| 桌面主流程 | `desktop`、`download_ui`、`preferences` | 拖放、启动时立即显示分享列表、小文件优先就绪、恢复中取消、下载交互、设置持久化 |
| 新增预览格式 | `preview_formats`、`mobile_receive`、`relay` | WebP、TIFF 解码，PDF 翻页和页码跳转，音频播放及分段请求，文本直接编辑，表格键盘输入和原文互切，缺列、引号、跨页字段和混合行尾，代码原文高亮、JSON 长整数和重复键、未保存标记、外部修改时的重新加载和强制保存、删除原件后强制保存 |
| 预览 | `preview`、`mobile_receive`、`video` | 标签切换动画、Markdown 跨页排版、大表格按可见区域绘制、密集文本和跨段 Unicode、长行和便签分页、静态 HTML 和 SVG、渐进式 JPEG 首轮扫描、GIF 播放、慢网络下的预读、重试与取消、[测试视频](../test/colors.mp4)的暂停定位、连续拖动、松手后进度保持、网络无响应时关闭预览、读取端列表与预览联动、同版断线续播和换版停播 |
| 菜单与窗口 | `menu`、`tray`、`about` | 标题菜单、[托盘](../test/tray_test.cpp)、关于页和许可说明 |
| 风格与语言 | `themes`、`languages`、`mobile_themes` | 多语言布局、主题与网页配色 |
| 列表交互 | `selection`、`scrolling`、`list_motion` | 多选、滚动、分页、列表动画、文本与媒体混排时的读取端列对齐、长路径省略和窄窗口提示 |

### 界面交互回归

按[界面交互规则](development.md#界面交互规则)检查新增控件及其所在的弹窗、菜单和滚动区域。桌面端可用以下命令运行相关测试，其中 `mobile_receive` 同时检查网页交互。

```sh
ctest --test-dir build -C Release --output-on-failure -R "^(scrolling|preview_formats|mobile_receive|list_motion|selection|video|themes)$"
```

- [ ] 在文字按钮、图标按钮、标签、菜单、开关和复选框上移动鼠标。可用时显示手形，禁用时恢复默认，检查状态切换和按钮边缘。
- [ ] 设置和预览的标签栏不随鼠标拖动或滚轮横移。标签获得焦点后，左右方向键仍可切换页面。
- [ ] 在列表、设置、读取端详情、文本、表格和图片中分别测试滚轮、触控板和拖动滚动条。输入停止后位置应保持不变。触摸屏上用手指快速滑动，再用鼠标按下或滚轮打断惯性。
- [ ] 在桌面和网页打开自己的 CSV 或 TSV。单击后输入不改值，双击或按 `F2` 可编辑。检查输入法确认候选词、`Alt+Enter` 替换选区换行、两种回车结束编辑、切换原文保留草稿以及保存后重新打开。外部文件仍为只读。
- [ ] 最小窗口宽度下混排长路径视频、文本和便签。让读取端数量从零变为非零再归零，检查提示和详情，确认路径未进入隐藏按钮的预留区域，操作列没有移动。

### Linux 便携版升级回归

`updates` 覆盖 Riwo 动态库软链接不变、指向新版本、与普通文件互换、自检失败回滚，以及拒绝不符合包布局的链接。发布前还应分别从上一版本和当前版本的 TGZ 直接解包，保留原始链接，在隔离的用户配置下用新包内的 `RiwoUpdater` 升级旧目录。确认助手退出码为 0、重启后版本正确、额外文件保持原样。再在新副本中损坏中文翻译，验证自检失败后能恢复原文件和链接。单独对两份包运行 `--check-runtime` 无法覆盖文件替换过程。

## 版本验证记录

### 0.1.2 发布前回归

Windows x64 和 WSL2 Ubuntu 26.04.1 x86-64 均使用 Qt 6.5.2 和 Release 配置。分别从 Riwo 源码联合构建，再使用同一份 Riwo 安装出的 SDK 构建。网页测试共 77 个用例，在 CTest 中计为一项。

| 平台 | 两种构建各自的结果 | 额外验证 |
| --- | --- | --- |
| Windows | 22 项通过，0 项跳过。ZIP 和 NSIS 解包后 244 个应用文件一致 | D3D11 和 OpenGL 三组视频测试通过。用实际 ZIP 验证 0.1.1 升级文件替换及失败回滚，未执行更新助手重启 |
| Linux | 默认 DejaVu Sans 字体下 21 项通过，0 项跳过。TGZ、DEB 解包后自检通过 | 联合构建在 Ubuntu 字体下也通过 21 项。保留 TGZ 原始软链接，从 0.1.1 升级、重启及失败回滚通过 |

以上结果未覆盖安装向导、系统安装卸载、真实手机、跨物理设备传输及 macOS。

### 迁移至 CPack 时的历史记录

下表记录 Riwo Drop 1.0 迁移至 CPack 时的测试。它描述当时的构建结果，后续提交应重新验证。

| 平台 | 构建条件 | 实测结果 |
| --- | --- | --- |
| Windows x64 | VS 2022、Qt 6.5.2、Release | 19 项通过，0 项跳过。ZIP 和 NSIS 安装程序解出的 236 个应用文件逐一匹配，两份程序均通过自检 |
| WSL2 Ubuntu 26.04.1 x86-64 | GCC 16、Qt 6.5.2、Release | 19 项通过，0 项跳过。TGZ 和 DEB 解包后自检通过，直接安装目录与 DEB 的应用库目录一致 |
| Linux 版本对照 | 临时 Qt 6.10.2，迁移打包流程前的对照测试 | 16 项通过。`download_ui` 未找到下载菜单项，`preview` 未能用 Esc 关闭预览，`nearby` 的 HTTP/1.1 请求超时 |
| macOS | 仅有打包配置 | 尚未实机验证 |

Windows 自检还做了反向验证。在临时安装副本中移开 `translations/qt_zh_CN.qm` 后，自检按预期返回 6。测试之后已恢复该文件。

本次验证覆盖构建、自动化测试、临时安装目录、解包和离屏自检。Windows 安装向导、DEB 系统安装与卸载、真实手机和跨设备网络需要单独验收。

## 跨设备验收

在可信且允许设备互访的局域网中，使用不含敏感信息的样例文件。

1. 在第一台电脑添加一个小文件和一条便签。开始分享后，第二台电脑应在「外部分享」看到两项，手机扫码应能打开同一清单。
2. 第二台电脑下载文件，确认内容一致。取消第一台电脑的分享，第二台电脑已保存的副本应仍可打开。
3. 手机网页选择文件，验证发布时只提交元数据。另一部手机扫描网页右上角的二维码，下载同一文件，检查发送速度、直连和断线回退。两台电脑分别从「外部分享」下载并核对内容。关闭最后一个发送页后确认网页分享撤下、本地副本保留。
4. 更改有效期并重新扫码。旧链接应失效，新链接可用。最后停止分享，确认桌面和网页入口均已关闭。
