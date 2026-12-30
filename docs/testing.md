# 测试与验收

[首页](../README.md) · [构建](development.md) · [选择测试](#按改动选择测试) · [跨设备验收](#跨设备验收) · [打包](packaging.md)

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

完整注册条件见 [CMakeLists.txt](../CMakeLists.txt)。桌面窗口测试大多由 [window_test.cpp](../test/window_test.cpp) 按启动参数分发到 [各业务测试文件](../test/window/)，共享的窗口夹具在 [desktop.h](../test/window/desktop.h)。网页测试使用 [统一入口](../test/receive_test.mjs)，也可单独运行某一组，如 `node --test test/receive/transfers.mjs`。

| 改动 | CTest 名称 | 重点检查 |
| --- | --- | --- |
| [文件服务](../test/relay_test.cpp) | `relay` | 范围请求、文件替换、版本拒绝、访问节点信息隔离、网页归属、撤销和过期 |
| [发现](../test/nearby_test.cpp)和[清单](../test/catalog_test.cpp) | `nearby`、`catalog` | 多网卡、端口、刷新合并、乱序、断线恢复 |
| [代理](../test/proxy_test.cpp) | `proxy` | 直连、HTTP CONNECT、SOCKS5、代理切换、Linux 环境变量与绕过规则、指纹和 IP 校验、拒绝、取消、超时及更新证书校验 |
| [下载](../test/download_test.cpp) | `download`、`download_ui`、`download_history` | 分片续传、直连与转发、校验失败、副本保护、网络预览计数，以及连续删除三个编号副本后 1,200 毫秒内恢复原件记录 |
| [网页](../test/receive_test.mjs) | `mobile_receive` | 扫码、按需发布、直连回退、预览状态、刷新和缓存 |
| 进程与主窗口 | `instance`、`desktop`、`preferences` | 重复启动提示、退出后重新启动、拖放、启动恢复、设置持久化 |
| 窗口动画 | `window_motion` | 最大化和还原过程中的标签指示线对齐、窗口位置、圆角和最小化 |
| 截图 | `screenshot`、`hotkey_windows` | 离屏选区调整、主题切换、工具栏过渡、字号下拉框、文字框伸缩和换行、重新编辑、描边文字在选区四角和中央的像素对比、撤销、复制、钉图关闭、图片便签分享、预览、再次标注、保存、另存和恢复。检查新截图、重新框选和重启后默认无工具选中，手动选择工具后恢复各自设置。靠近屏幕边缘时在同一位置再次点击七种工具，检查退出、移动选区和保留标注。再次点击粗细、主色、描边或表情时只复位该项。内置 OCR 时检查弹框位置和全自动混排识别。Windows 另测原生热键注册、消息和释放 |
| 文字识别 | `ocr`、`ocr_bundled` | 用本地生成的样图验证异步识别。基础测试在没有引擎时跳过。内置引擎另测 12 种语言、小字号混排和深色多行文字。当系统缺少字形，动态样图只检查数字及模型文件。两张固定样图始终校验简体中英混排和完整韩文 |
| 预览与编辑 | `preview`、`preview_modes`、`preview_formats` | 默认渲染、同名文件的独立选择、重启后的默认值、长文分页、表格编辑、保存冲突、图片、PDF 和音频 |
| 视频 | `video`、`video_windows` | 播放、拖动定位、断线重试、换版停播。后者仅在 Windows 注册 |
| 菜单与展示 | `menu`、`tray`、`about`、`themes`、`mobile_themes`、`languages` | 菜单、托盘、组件许可、桌面和网页配色、多语言布局 |
| 列表交互 | `selection`、`scrolling`、`list_motion` | 多选、滚动、动画、窄窗口、访问节点按钮及列对齐 |
| [软件更新](../test/update_test.cpp) | `updates`、`about` | 版本选择、主备切换、下载校验、安装和回滚 |

例如，修改访问节点显示后，可一起验证服务、桌面、网页和视频预览。只修改网页脚本时也可单独执行最后一行。

```sh
ctest --test-dir build -C Release --output-on-failure --no-tests=error -R "^(relay|download_ui|download|download_history|mobile_receive|list_motion|video|video_windows)$"
node --test test/receive_test.mjs
```

修改 HTTP 客户端后，运行下列用例。`proxy` 检查等待响应头时取消 GET 和销毁 HEAD 能否断开连接，同时验证其他请求能完成并复用连接。`download` 检查暂停时四个等待响应头的分片是否全部断开。`preview` 和 `video` 覆盖预览关闭和视频分段读取。

```sh
ctest --test-dir build -C Release --output-on-failure --no-tests=error -R "^(proxy|download|preview|video|video_windows|catalog|updates)$"
```

## 测试环境

- **缺少网页测试时**，检查 `node --version`。将 Node.js 18.1 及以上版本放入 PATH 后重新配置 CMake。网页脚本用例在 CTest 中合并为 `mobile_receive` 一项。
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

### 界面截图

下面的命令只为本次测试开启截图。到测试工作目录（通常是 `build/`）查看 `qml-reader-active.png`、`qml-reader-narrow.png` 和 `qml-reader-tip.png`。

```sh
cmake -E env RIWODROP_SHOTS=1 ctest --test-dir build -C Release -R "^(list_motion|themes)$" --output-on-failure
```

按[界面交互规则](development.md#界面交互规则)复查实际窗口。让文本、便签和长路径视频出现在同一页。访问节点数量从零变为非零再归零时，节点图标和数字应无底色，操作列保持对齐。检查鼠标悬停提示、键盘操作、触摸惯性及滚轮打断。

`themes` 会在同一组按钮上切换全部主题。查看 `qml-protection-themes.png`，每行的圆点代表该主题的主色。检查三级颜色与主色的区别。常规和悬停时，图标和文字与底色的对比度至少为 4.5∶1。边框和键盘焦点与面板、输入区域、悬停行、选中行的对比度至少为 3∶1。`mobile_themes` 核对网页收到的全部颜色与桌面一致。

共享保护回归还覆盖 `list_motion`、`preview_formats`、`download_ui`、`selection`、`video` 和 `mobile_receive`。窄窗口切换长译文后，确认分享按钮与路径仍需留出间隔。模拟访问中保存、同路径替换、覆盖和取消，检查确认前不会发布新文件或丢失草稿。启用截图后可查看 `qml-protection-*.png`。

### Windows 视频纹理共享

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
4. 手机网页发布文件，保持发送页在线。电脑首次预览时应显示「远程文件 · 网络访问」，手机端可看到访问节点，进入多选后仍能看到数量。点击节点详情并从右上角关闭。另一部手机和电脑分别下载，检查直连和断线回退。电脑从「外部分享」再次打开同版本文件时应显示「已下载 · 本地文件」，手机端不新增节点。关闭最后一个发送页，确认条目撤下，已下载副本仍然保留。
5. 在 A 修改有效期，验证旧链接失效、新二维码可用。停止分享后，确认其他设备无法继续从 A 获取文件。

## 构建与升级回归

修改依赖选择逻辑时，分别用[已安装的 SDK 和 Riwo 源码](development.md#选择-riwo-依赖)构建、测试、打包并自检。指定源码应优先于 SDK，清空 `RIWO_SOURCE` 后应恢复查找 SDK。无效源码路径和缺少所需 SDK 都应在配置时给出错误。

验证 Windows 安装版升级时，在隔离系统中选择含中文和空格的安装路径。确认应用内更新只需批准系统权限，不弹出安装向导，原目录、卸载入口和额外文件均保留。取消授权后应保持原版本。直接启动安装包时应仍有安装向导。

验证便携版升级时，每个场景使用独立的上一版本副本。Linux 请直接解压 TGZ，核对 Riwo 动态库的相对链接与目标。

1. 使用完整候选包升级，检查重启、版本号和额外文件。分别验证「稍后手动重启」和「自动重启」。前者在收进托盘时继续分享，正常退出后才安装且不会自动打开。后者应在新版通过自检后打开一次。在手动模式下重新打开更新窗口并改选自动重启，确认只安装一次。
2. 保留旧版的 `translations/qt_zh_CN.qm`，分别移走或损坏候选包中的同名文件。更新助手应在写入前拒绝候选包，返回 6。核对旧目录的文件摘要，确认旧版可以重启。
3. 运行 `ctest --test-dir build -C Release -R "^updates$" --output-on-failure`。该用例还会模拟候选包通过[运行时自检](packaging.md#运行时自检)、替换后自检失败，验证已写入的文件被恢复、新增文件被移除。
