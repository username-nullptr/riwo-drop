# 架构与数据流

[首页](../README.md) · [构建](development.md) · [测试](testing.md) · [发布](packaging.md)

下文把显示二维码的电脑称为**主机**。它提供网页、维护分享清单，也可以转发文件。追踪一次传输时，要分别确认谁维护清单、谁提供文件内容。

例如，手机扫码分享一张照片后，主机在「外部分享」列出照片，其他电脑也能发现它。照片仍由手机网页提供。接收端完成下载后才有可以离线打开的副本。

## 从哪里读代码

| 想追踪的行为 | 从这里开始 |
| --- | --- |
| 第一次启动、重复启动、恢复窗口 | [启动与桌面界面](#启动与桌面界面) |
| 为什么同一文件在手机和电脑上归属不同 | [端点与清单](#端点与清单) |
| 扫描磁盘、发布网页文件、直连与转发 | [文件从哪里来](#文件从哪里来) |
| 排队、暂停、处理重名、恢复下载记录 | [版本与下载](#版本与下载) |
| 打开预览、编辑原件、统计读者 | [预览与访问节点](#预览与访问节点) |
| 截图、识别文字、重新标注图片便签 | [截图与文字识别](#截图与文字识别) |
| 给文件增加属性、兼容旧记录 | [数据字段的边界](#数据字段的边界) · [本地数据](#本地数据) |
| 检查更新、安装与回滚 | [updates.cpp](../src/updates/updates.cpp) 选择版本和下载包，[updater.cpp](../src/updates/updater.cpp) 等待退出并安装，[updatefiles.cpp](../src/updates/updatefiles.cpp) 处理文件替换和回滚 |

## 启动与桌面界面

[main.cpp](../src/main.cpp) 先处理 [`--check-runtime`](packaging.md#运行时自检)。自检使用临时配置和空网卡列表，离屏加载主界面。正常启动才进入 [startInstance()](../src/app/instance.cpp)。

启动时通过 `riwo::system::process::set_single()` 获取锁持有者的进程 ID，并与 `self_pid()` 比较。检测到已有实例时，新进程按已保存的主题和语言加载 [Startup.qml](../src/qml/Startup.qml)，关闭提示后退出。这个分支不创建 `Controller`，也不会恢复分享或启动设备发现。

主实例构造 [Controller](../src/app/controller.cpp)，恢复设置和本机文件列表，启动设备发现。如果保存了分享地址，还会尝试恢复分享。`Controller::load()` 给 [Main.qml](../src/qml/Main.qml) 注册下列对象。主窗口加载成功后，`main.cpp` 连接[托盘菜单](../src/app/traymenu.cpp)，添加命令行传入的文件并启动更新检查。

| QML 中的名字 | C++ 对象 | 主要调用方 |
| --- | --- | --- |
| `bridge` | `Controller` | [SharePanel.qml](../src/qml/sharing/SharePanel.qml) 控制网页地址、有效期和开关，[SettingsPage.qml](../src/qml/settings/SettingsPage.qml) 修改首选项 |
| `downloads` | `Downloads` | [FilePane.qml](../src/qml/sharing/FilePane.qml) 显示外部分享、当前任务和已下载副本 |
| `filePreview`、`videoPlayback` | `Preview`、`VideoPlayback` | [PreviewSheet.qml](../src/qml/preview/PreviewSheet.qml) 和 [VideoPreview.qml](../src/qml/preview/VideoPreview.qml) |
| `screenshot` | `Screenshot` | 主窗口响应[横幅](../src/qml/window/Hero.qml)和快捷键的截图请求 |
| `updater` | `Updates` | [UpdateSheet.qml](../src/qml/settings/UpdateSheet.qml) 显示版本、下载进度和重启选项 |

重复启动时，`Controller::loadStartup()` 只给 `bridge` 提供主题、调色板和生效语言。共用控件如果读取其他主窗口属性，也要检查 [instance 测试](../test/instance_test.cpp)。

## 端点与清单

`Controller::bindings()` 根据[可用网卡](../src/network/interfaces.cpp)构造 [Bindings](../src/share/relay.h)。`web` 和 `adapterId` 指定网页入口，`lan` 列出桌面分享地址。[Relay](../src/share/relay.cpp) 为它们分别监听端口。网页网卡掉线时，`State::link` 可以为空，其他网卡上的桌面传输仍能继续。`State::running()` 依据 `discoveryId` 判断会话是否开启。

```mermaid
flowchart LR
    A["其他桌面端"] <-->|"UDP 发现、HTTP(S) 清单"| K["NearbyCatalog"]
    A <-->|"各网卡的 LAN 入口"| R["Relay"]
    W["手机浏览器"] <-->|"选定的网页入口"| R
    R -->|"State 快照"| C["Controller"]
    K -->|"附近设备的文件和撤销原因"| C
    C -->|"分享命令和网页可见的外部清单"| R
    C -->|"setAvailable"| D["Downloads"]
    C -->|"本机分享"| Q["FilePane.qml"]
    D -->|"外部分享、正在下载、已下载"| Q
```

`Relay` 的 I/O 线程通过观察者送出 [State](../src/share/relay.h) 快照。`Controller` 用 Qt 队列连接把快照交给界面线程的 `update()`。`shareCommand` 标记最近完成的分享命令，启动或停止尚未完成时，文件变化和读者通知仍可到达。

| 目标 | 清单如何生成 |
| --- | --- |
| 桌面「本机分享」 | `Controller::refreshShares()` 按 `state.localShares` 的顺序填入已扫描的本机条目。恢复中的文件可以先显示占位行 |
| 桌面「外部分享」 | `Controller::merge()` 把本机托管的网页文件与 `NearbyCatalog::files()` 合并，交给 `Downloads::setAvailable()` |
| 扫码网页 | `Relay::setExternal()` 接收附近电脑的清单。网页还能看到主机的本机文件和它托管的网页文件，按浏览器归属区分「本机分享」与「外部分享」 |
| 其他桌面端 | LAN 清单只公布主机自己的文件和它托管的网页文件，避免多台电脑相互转发清单 |

网页读取附近电脑的文件时，直接请求该电脑的 LAN 地址。主机根据发现结果和文件 ID 构造 URL。因此，手机能打开主机的网页，仍可能无法访问另一台电脑的文件。

### 发现与刷新

[nearby.cpp](../src/network/nearby.cpp) 负责发出探测和响应查询。[NearbyCatalog](../src/network/nearbycatalog.cpp) 维护每个端点的请求和上次有效清单。默认时间参数在 [nearby.h](../src/network/nearby.h)。

1. 桌面端默认每 2.2 秒在直连 IPv4 网段发起 UDP 广播和组播，使用端口 `47529` 和组播地址 `239.255.71.89`。回复给出桌面服务端口和会话信息。接收方从数据报取得对端 IP。
2. 首次发现设备或 `revision` 增加时请求清单。版本未变化时约每 30 秒复查，旧端未提供版本时每轮复查。请求未完成时，新通知合并为一次补查，旧响应会被丢弃。
3. 短暂错误保留上次有效结果。约 7 秒收不到回复或持续取不到清单时，下一轮扫描会移除离线来源。有效空清单、404 和 410 可以直接清除该端点的条目。
4. 网页通过 `/live` 接收刷新通知，并周期性复查清单。网页重连时，发送页重新声明自己能提供的文件。

### 加密传输与代理

「启用加密传输」沿用 `network/https` 偏好。开启时清除此前的发现记录并停止旧的 UDP 监听。Asio 在每轮、每张网卡上只发送版本头和临时 X25519 公钥。设备名、端口、会话 ID、清单版本和 TLS 指纹放在加密回复中。回复使用 [OpenSSL HPKE](https://docs.openssl.org/3.5/man3/OSSL_HPKE_CTX_new/)（[RFC 9180](https://www.rfc-editor.org/rfc/rfc9180.html) 基础模式，HKDF-SHA256、AES-256-GCM），将探测包作为附加认证数据。接收端丢弃解密失败、缺少指纹或来自上一轮的回复。关闭开关时也发送旧版探测，以便发现明文分享。

免配对发现没有预先信任的设备身份。同网段设备仍能主动查询分享。IP、端口等网络元数据仍然可见。系统 DNS 和代理协商由网络环境决定，传输加密不能替代可信局域网。

桌面端的清单、下载、预览和更新统一使用 [Riwo HTTP 客户端](../src/network/httpclient.cpp)。[network.cpp](../src/network/network.cpp) 实现带宽限制，发送和接收分别计量。连接池按代理、指纹和用途隔离。

- 局域网 HTTPS 使用 [tls.cpp](../src/network/tls.cpp) 生成的会话证书。[pinnedconnector.cpp](../src/network/pinnedconnector.cpp) 实现 Riwo 的 `transport_connector`，通过 Asio 直连或建立 HTTP CONNECT、SOCKS5 隧道。发出请求路径前检查证书指纹、IP 和有效期。代理拒绝连接、超时或指纹不符都会终止请求。
- 普通 HTTP 和软件更新使用 Riwo 内置代理支持。更新使用系统信任的根证书和重定向白名单。
- 「跟随系统」在 Windows 上由 [platformnetwork.cpp](../src/network/platformnetwork.cpp) 通过 [Windows 代理配置接口](https://learn.microsoft.com/en-us/uwp/api/windows.networking.connectivity.networkinformation.getproxyconfigurationasync?view=winrt-28000) 查询路由，在 Linux 上由 Riwo 读取代理和绕过规则环境变量。桌面联网代码仅在枚举网卡时调用 Qt Network。

每个请求在等待响应头之前就持有自己的会话流。取消预览、暂停下载或销毁回复时，客户端在网络线程上取消对应的流。正常读到末尾时释放流引用，后续分片可以复用连接。升级 Riwo 时需检查 `httpclient.cpp` 使用的 `riwo::http::detail::client_state` 接口，并回归取消与连接复用。

### HTTP 接口

以下路径相对于网页前缀 `/s/{key}` 或 LAN 前缀 `/lan/{peer}`。两者的会话标识分别生成。日志和问题报告中请隐去真实标识。

| 入口 | 方法与相对路径 | 职责 |
| --- | --- | --- |
| 两者 | `GET /files` | 文件、版本、撤销原因和剩余时间 |
| 两者 | `GET /get/{id}`、`HEAD /get/{id}` | 全文、Range 分片、媒体和提交前版本检查 |
| 两者 | `GET /get/{id}/view?v={sha256}` | 在指定版本的远程预览打开期间维持连接 |
| 两者 | `POST /connect/{id}` | 协商与网页发送端的直连 |
| 网页 | `GET /s/{key}`（完整路径）、`GET /preview/{module}` | 接收页及内置 PDF、TIFF 解码模块 |
| 网页 | `GET /live` | 升级为 WebSocket，用于通知、身份绑定和按需取块 |
| 网页 | `POST /publish`、`POST /remove/{id}` | 登记或撤下当前浏览器拥有的分享 |
| 网页 | `GET /upload`、`POST /upload` | 兼容需要查询上传偏移或提交文件内容的客户端 |

## 文件从哪里来

### 桌面文件

1. 拖放和文件选择对话框都调用 `Controller::addFiles()`。它过滤非本地 URL、按路径去重，再调用 `Relay::share()`。纸飞机和拖入提示由 [Hero.qml](../src/qml/window/Hero.qml) 响应主窗口的拖放状态。
2. `Relay` 在 I/O 线程预留名额，把准备工作交给磁盘线程。[scanFile()](../src/files/filescan.cpp) 读取原件，计算整份文件和每 512 KiB 数据块的摘要，识别预览类型。文字和图片便签先写入应用数据目录。清单中的文字便签摘录最多占 192 个 UTF-8 字节。
3. 扫描结果回到 I/O 线程，更新 `State::items` 并通知界面和接收方。普通文件仍从原路径读取。加入「本机分享」不会自行开启分享，已有会话会发布新条目。

读取时检查[文件身份](../src/files/fileidentity.h)、大小、时间和块摘要。文件变化会中止旧请求并触发重新扫描。原路径出现替换文件时，可能需要发送方确认。`missing` 或 `review` 状态下不再提供该文件的内容。

### 网页文件

[receive.html](../src/web/receive.html) 管理连接、清单刷新和站点存储。[browser-upload.js](../src/web/browser-upload.js) 处理选择文件、便签和重试。当前主机在网页清单中声明 `onDemand: true`，网页调用 [browser-share.js](../src/web/browser-share.js) 计算 SHA-256 并向 `/publish` 登记名称、大小、摘要和预览信息。兼容旧主机的分片上传走 `/upload`。

[WebShares](../src/share/webshares.h) 分别记录文件归属和可以提供内容的连接。同一浏览器的多个标签页可共用发布身份，只有通过 `/live` 声明持有该文件的标签页才能响应取块请求。最后一个提供方断开后，主机留出约 2 秒供重连，再由定时检查撤下无人提供的条目。

| 接收方 | 数据路径 |
| --- | --- |
| 另一网页下载或通过 `readPreviewBytes()` 预览 | 主机交换协商信息，两个浏览器优先通过 WebRTC 传输。直连失败时只补取缺失的分片 |
| 另一桌面端下载 | 对 LAN 入口的按需文件，接收端在「直连」或「跟随系统」模式下尝试临时监听，发送页通过 WebSocket 回连。HTTPS 来源还需要接收端有可用的 TLS 上下文，回连使用 WSS |
| 主机下载、桌面远程预览、媒体播放、桌面指定代理或直连失败 | 主机向发送页按需请求最多 512 KiB 的块，通过 HTTP 或 HTTPS 响应转发。桌面端直连中断时从已写入的位置继续 |

网页的 `X-Riwo-Client` 身份留在主机来源内。请求其他电脑的文件时不携带该身份或分享页地址。浏览器本地保存的副本决定了刷新后能否恢复发送。

## 版本与下载

下载中有三个容易混淆的标识。前两个由 [Remote](../src/network/remote.h) 生成，第三个由下载历史分配。

| 标识 | 区分什么 | 典型用途 |
| --- | --- | --- |
| `identity()` | 主机 ID 和文件 ID | 判断同一条目是否换版或撤销 |
| `key()` | 在 `identity()` 后追加 SHA-256 | 定位一次下载的来源版本。不同发布者提供相同内容时仍可分别下载 |
| `recordId` | 本次运行中的一条本地副本记录 | 区分同版本的多个编号副本，避免确认删除期间误删复用该路径的新记录 |

支持 `versioned` 的来源通过 `v` 参数校验文件版本。正在重新检查源文件时返回 409，原件已删除或待确认替换时返回 410，摘要不一致时返回 412。接收端区分暂时离线和明确撤销，避免把旧版本的断点接到新内容上。

### 从点击下载到写入历史

1. [Downloads](../src/downloads/downloads.cpp) 接收 QML 的 `start()` 或 `startMany()`，按版本查找来源、检查目录并去重。清单变化时，`setAvailable()` 更新地址、标记离线或终止已撤销的任务。
2. [DownloadScheduler](../src/downloads/downloadscheduler.cpp) 在界面线程按入队顺序选出可运行任务。暂停、等待重连和等待重名确认的任务让出名额。同一目标路径或同一目录中相同摘要的文件不能同时写入。取消或暂停运行中的任务后，要等工作线程返回才释放名额。
3. `Downloads::launch()` 把任务交给工作线程。[transferengine.cpp](../src/downloads/transferengine.cpp) 的 `download()` 锁定断点文件，尝试直连或按范围读取。单个大文件最多并行请求 4 段，每段最多 2 MiB。按顺序写入保证 `.part` 始终是连续前缀。
4. 传输完成后，工作线程核对整份文件的 SHA-256，再发 HEAD 确认来源仍有效。提交前再次检查同名目标。如果目标在传输期间变化，返回冲突并保留断点，等待选择后再调度。
5. 结果回到界面线程。`Saved` 且目标文件存在时，[DownloadHistory](../src/downloads/downloadhistory.cpp) 添加记录、保存配置并更新监听。后台按文件身份、大小、修改时间和必要时的摘要复核副本。确认文件消失才移除记录，暂时无法访问会重试。重新下载会保留已修改的副本。

### 网页下载

[browser-selection.js](../src/web/browser-selection.js) 收集跨页选择，[browser-download.js](../src/web/browser-download.js) 管理队列和重名决策。网页按摘要、大小和分片序号缓存数据，重试只补缺失部分。内置下载器检查区间、长度和整份文件的 SHA-256，来源声明 `versioned` 时还会在保存前发 HEAD。浏览器原生的链接保存功能不经过这套逻辑。

## 预览与访问节点

[Preview](../src/preview/preview.cpp) 通过 `Controller::previewSource()` 解析来源。从「外部分享」打开时，`Downloads::row()` 优先提供同版本且状态正常的本地副本路径。远程预览走 `fetchPreview()`，播放器通过可定位的 `QIODevice` 和 `fetchMedia()` 读取分段数据。两者复用传输代码，不进入下载队列。

一条短便签可能在窗口出现前就传完。为跟踪预览窗口的生命周期，客户端预览支持版本检查的远程文件时另开 `/view` 响应流。服务端每秒发送一个换行符以检测断开。关闭预览会取消连接。连接中断时，客户端可单独重试，无须再下载文件内容。

每个桌面进程和浏览器标签页各生成一个临时 `node` 标识，用于文件请求、预览连接和直连协商。它独立于发布凭据，不参与授权。[ReaderTracker](../src/share/readertracker.cpp) 在每个文件下按来源 IP、客户端类型和标识合并请求，记录各端口。旧客户端没有有效标识时使用来源端口。一个节点的多段并行请求可共用一行，同一个 HTTP/2 连接上的多个标签页也能分别计数。

最后一个连接结束后保留约 1.4 秒，减少相邻分片造成的闪动。文件换版、撤销或会话结束会清除相应记录。普通 HEAD、本地预览和打开已下载副本不会建立远程预览连接。

桌面列表和预览共用 `Controller::readersChanged` 更新的数据。网页发布者通过自己的 WebSocket 和清单取得详情，按相同规则合并直连记录。LAN 清单和持久化记录中不包含访问节点详情。

### 内容处理

- 长文本先读取首段，再预读相邻段。桌面端用 [PreviewTable.qml](../src/qml/preview/PreviewTable.qml) 编辑单元格。表格解析和代码着色规则由两端共用的 [structured-preview.js](../src/web/structured-preview.js) 提供。桌面保存时由 `Relay` 重新检查磁盘版本，使用 `QSaveFile` 写回。
- 标记文档按静态内容渲染。[previewrender.cpp](../src/preview/previewrender.cpp) 在后台绘制可见区域。网页端由 [browser-preview.js](../src/web/browser-preview.js) 管理预览、读者和草稿，[browser-formats.js](../src/web/browser-formats.js) 处理格式、分页、Worker 和沙箱页面。
- [PreviewImage.qml](../src/qml/preview/PreviewImage.qml) 处理图片展示和缩放。PDF 按页渲染，渐进式 JPEG 可先显示低清画面。[videoplayback.cpp](../src/preview/videoplayback.cpp) 按需读取音视频。在支持 D3D11 纹理共享的 Windows 设备上可共享视频纹理，其他情况使用通用帧传递路径。

## 截图与文字识别

[Screenshot](../src/capture/screenshot.cpp) 管理快捷键，抓取各屏幕画面并为每块成功抓取的屏幕创建 [CaptureOverlay](../src/capture/captureoverlay.cpp)。[Capture.qml](../src/qml/capture/Capture.qml) 处理工具栏、文字编辑和识别面板，选区计算、标注绘制和导出由 C++ 完成。

- 复制、另存和[钉图](../src/qml/capture/PinnedPicture.qml)只处理本地图片。Windows 和 Linux x64 的「提取文字」默认在工作线程调用 [recognizeText()](../src/capture/ocrpaddle.cpp)。[文本检测](../src/capture/textdetector.cpp)定位文字框，[图标过滤](../src/capture/ocricons.cpp)检查控件形状，PP-OCRv5 通过本地 CPU 识别并按行组合文字。构建时也可选择[旧版 Tesseract](../src/capture/ocr.cpp)。
- 「分享」发出 `shareRequested`，`Controller` 切换到「本机分享」并调用 `Relay::imageNote()`，随后走桌面文件的准备流程。
- 在图片便签预览中重新标注时，`Preview::annotateRequested` 触发 `Screenshot::annotate()`。完成后 `annotated` 将结果交回 `Preview::applyAnnotation()`，用户保存时才写回原条目。

## 数据字段的边界

增加 [Item](../src/share/relay.h) 属性时，按使用场景分别检查以下位置。例如，网络中的 `size` 是字节数，桌面列表中的 `size` 已经格式化，原始字节数放在 `bytes`。

| 数据去向 | 代码与约束 |
| --- | --- |
| 发送给其他设备 | [manifestFile()](../src/files/filemetadata.cpp) 生成公开字段，调用方补充主机、归属和访问地址。排除本地路径、访问节点详情和任务进度 |
| 接收附近清单 | [parseManifest()](../src/network/nearbycatalog.cpp) 校验主机、ID、摘要和大小，处理旧端缺失的格式提示。无效响应不能当作空清单 |
| 桌面列表 | [displayFile()](../src/files/filemetadata.cpp) 生成通用显示字段。本机列表、下载任务和副本各自补充路径、缩略图或进度。它与 `manifestFile()` 共用的 `contentFields()` 只放允许公开的内容 |
| 重启恢复 | [DownloadRecord](../src/downloads/downloadrecord.cpp) 的 `settings()` 按字段写入，`restore()` 兼容旧记录并从本地副本重读便签摘录。下载历史另行分配 `recordId` |

## 本地数据

| 内容 | 保存位置和保留方式 |
| --- | --- |
| 设置、分享路径、下载记录 | Qt 用户级 INI。Windows 通常在 `%APPDATA%\Riwo\RiwoDrop.ini`，Linux 在 `$XDG_CONFIG_HOME/Riwo/RiwoDrop.ini`，未设置时使用 `~/.config/Riwo/RiwoDrop.ini` |
| 分享恢复 | `share/files` 保存条目 ID、路径和已确认的摘要。正常退出或更新时保留 `share/address` 与 `share/adapter`，供启动时恢复分享。停止或到期时将选择移到 `share/lastAddress` 与 `share/lastAdapter`，仅用于预选网卡 |
| 文字和图片便签 | `QStandardPaths::AppLocalDataLocation` 下的 `notes/`，取消分享后保留 |
| 下载副本 | `download/records` 记录已保存的副本。运行中的任务队列不写入 INI |
| 断点文件 | 目标目录中的 `.riwo-<SHA256>.part`，按内容区分 |
| 网页身份、文件副本与下载分片 | 同源 localStorage 和 IndexedDB，受浏览器存储策略及配额限制 |
| 分享链接密钥、访问节点详情、最近 200 条事件 | 仅保留在运行中的进程里 |
