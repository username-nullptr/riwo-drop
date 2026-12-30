# 架构与数据流

[首页](../README.md) · [构建](development.md) · [测试](testing.md) · [发布](packaging.md)

Riwo Drop 的桌面进程兼任文件服务和网页服务器。手机扫码加载的 HTML、脚本和解码模块都来自这台电脑。下文称它为**主机**。文件的提供方可能是主机、打开网页的手机，或另一台电脑。

## 从哪里读代码

| 要追踪的行为 | 入口 |
| --- | --- |
| 启动、单实例检查、托盘 | [main.cpp](../src/main.cpp) → [instance.cpp](../src/app/instance.cpp)、[traymenu.cpp](../src/app/traymenu.cpp) |
| 用户操作、设置、列表合并 | [Main.qml](../src/qml/Main.qml) → [controller.cpp](../src/app/controller.cpp) |
| 发布、读取、撤销、过期 | [relay.cpp](../src/share/relay.cpp) 管理会话和 HTTP 请求，[filescan.cpp](../src/files/filescan.cpp) 检查原文件 |
| 文件清单、访问节点、网页归属 | [filemetadata.cpp](../src/files/filemetadata.cpp)、[readertracker.cpp](../src/share/readertracker.cpp)、[webshares.h](../src/share/webshares.h) |
| 发现设备、拉取清单 | [nearby.cpp](../src/network/nearby.cpp) → [nearbycatalog.cpp](../src/network/nearbycatalog.cpp) |
| 下载调度和传输 | [downloads.cpp](../src/downloads/downloads.cpp) → [downloadscheduler.cpp](../src/downloads/downloadscheduler.cpp) → [transferengine.cpp](../src/downloads/transferengine.cpp) |
| 本地副本、监听与配置 | [downloadhistory.cpp](../src/downloads/downloadhistory.cpp)、[downloadrecord.cpp](../src/downloads/downloadrecord.cpp) |
| 桌面预览 | [PreviewSheet.qml](../src/qml/preview/PreviewSheet.qml) → [preview.cpp](../src/preview/preview.cpp)、[previewrender.cpp](../src/preview/previewrender.cpp)、[videoplayback.cpp](../src/preview/videoplayback.cpp) |
| 浏览器发布和接收 | [receive.html](../src/web/receive.html)、[browser-share.js](../src/web/browser-share.js)、[browser-upload.js](../src/web/browser-upload.js)、[browser-download.js](../src/web/browser-download.js) |
| 网页预览、渲染和多选 | [browser-preview.js](../src/web/browser-preview.js)、[browser-formats.js](../src/web/browser-formats.js)、[browser-selection.js](../src/web/browser-selection.js) |
| 证书、代理、带宽 | [tls.cpp](../src/network/tls.cpp)、[httpclient.cpp](../src/network/httpclient.cpp)、[pinnedconnector.cpp](../src/network/pinnedconnector.cpp)、[platformnetwork.cpp](../src/network/platformnetwork.cpp)、[network.cpp](../src/network/network.cpp) |
| 检查和安装更新 | [updates.cpp](../src/updates/updates.cpp) → [updater.cpp](../src/updates/updater.cpp)、[updatefiles.cpp](../src/updates/updatefiles.cpp) |

启动时通过 `riwo::system::process::set_single()` 获取锁持有者的进程 ID，并与 `self_pid()` 比较。检测到已有实例时，新进程显示提示，关闭提示后退出。已有窗口和分享列表保持原样。

## 端点与清单

`Controller` 根据可用网卡构造 `Bindings`。`web` 和 `adapterId` 指定网页入口，`lan` 列出桌面分享地址。`Relay` 为它们分别监听端口。网页网卡短暂掉线时，其他网卡上的桌面传输可以继续。

```mermaid
flowchart LR
    A["其他桌面端"] <-->|"UDP 发现"| N["Nearby"]
    A <-->|"清单与文件"| L["各网卡的 LAN 入口"]
    W["手机浏览器"] <-->|"网页、文件、WebSocket"| S["选定的网页入口"]
    L --- R["Relay"]
    S --- R
    R -->|"State 快照"| C["Controller"]
    N --> K["NearbyCatalog"]
    K -->|"附近的分享"| C
    C -->|"列表和操作"| Q["Qt Quick"]
    C -->|"会话命令、网页可见的外部清单"| R
```

同一份手机文件在手机网页属于「本机分享」，在主机桌面属于「外部分享」。`Controller::merge` 将主机托管的网页文件和附近设备的清单合并给桌面下载器。网页还能看到主机发现的其他电脑，访问这些文件时直接请求对应电脑。

**LAN 清单只公布本机文件和本机托管的网页文件。** 主机不会把附近电脑的清单再次广播，避免多台设备互相转发同一个条目。

### 发现与刷新

1. 桌面端默认每 2.2 秒在直连 IPv4 网段发起 UDP 广播和组播，使用端口 `47529` 和组播地址 `239.255.71.89`。回复给出桌面服务端口和会话信息。接收方从数据报取得对端 IP。
2. 首次发现设备或 `revision` 增加时请求清单。版本未变化时约每 30 秒复查。一个请求尚未完成时，新通知合并为一次补查。
3. 短暂错误保留上次有效结果。约 7 秒收不到回复或持续取不到清单时，下一轮扫描会移除离线来源。有效空清单、404 和 410 可以直接清除该端点的条目。
4. 网页通过 `/live` 接收刷新通知，并周期性复查清单。网页重连时，发送页重新声明自己能提供的文件。

「启用加密传输」沿用 `network/https` 偏好。开启时清除此前的发现记录并停止旧的 UDP 监听。Asio 在每轮、每张网卡上只发送版本头和临时 X25519 公钥。设备名、端口、会话 ID、清单版本和 TLS 指纹放在加密回复中。回复使用 [OpenSSL HPKE](https://docs.openssl.org/3.5/man3/OSSL_HPKE_CTX_new/)（[RFC 9180](https://www.rfc-editor.org/rfc/rfc9180.html) 基础模式，HKDF-SHA256、AES-256-GCM），将探测包作为附加认证数据。接收端丢弃解密失败、缺少指纹或来自上一轮的回复。关闭开关时也发送旧版探测，以便发现明文分享。

免配对发现没有预先信任的设备身份。同网段设备仍能主动查询分享。IP、端口等网络元数据仍然可见。系统 DNS 和代理协商由网络环境决定，传输加密不能替代可信局域网。

桌面端的清单、下载、预览和更新统一使用 [Riwo HTTP 客户端](../src/network/httpclient.cpp)。普通 HTTP 和软件更新使用 Riwo 内置代理支持。局域网 HTTPS 使用 Riwo 的 `transport_connector` 接口，通过 Asio 直连或建立 HTTP CONNECT、SOCKS5 隧道。发送请求路径前，TLS 握手会检查证书指纹、IP 和有效期。代理拒绝连接、超时或指纹不符都会终止请求。连接池按代理、指纹和用途隔离。远程播放器通过可定位的 `QIODevice` 读取同一客户端提供的分段数据。更新单独使用系统信任的根证书和重定向白名单。

“跟随系统”在 Windows 上通过 [Windows 代理配置接口](https://learn.microsoft.com/en-us/uwp/api/windows.networking.connectivity.networkinformation.getproxyconfigurationasync?view=winrt-28000) 查询目标地址的路由，在 Linux 上由 Riwo 读取代理和绕过规则环境变量。桌面联网代码仅在[网卡枚举](../src/network/interfaces.cpp)时调用 Qt Network。Qt Core 负责向界面分发事件。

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

`Relay` 在准备阶段按路径去重，后台计算文件摘要、每 512 KiB 数据块的摘要和预览类型。普通文件直接从原路径读取，便签写入应用数据目录。清单中的便签摘录最多占 192 个 UTF-8 字节。

读取时检查文件身份、大小、时间和块摘要。文件变化会中止旧请求并触发重新扫描。原路径出现替换文件时，可能需要发送方确认。`missing` 或 `review` 状态下不再提供该文件的内容。

### 网页文件

网页先在浏览器中计算 SHA-256，向主机登记元数据。主机根据浏览器身份和条目标识确认归属。文件内容在接收方发起请求后传输。

| 接收方 | 数据路径 |
| --- | --- |
| 另一网页 | 主机交换协商信息，两个浏览器优先通过 WebRTC 传输 |
| 另一桌面端下载 | 接收端临时监听，发送页通过 WebSocket 回连请求方。启用加密传输时使用 WSS，复用接收端的 Riwo TLS 上下文 |
| 主机、播放器或直连失败的接收方 | 主机向发送页按需请求最多 512 KiB 的块，通过 HTTP 响应转发，启用加密传输时只用 HTTPS |

网页的 `X-Riwo-Client` 身份留在主机来源内。请求其他电脑的文件时不携带该身份或分享页地址。浏览器本地保存的副本决定了刷新后能否恢复发送。

## 版本与下载

`Remote::identity()` 由发布主机和文件 ID 组成。`Remote::key()` 再加入 SHA-256，用来区分同一条目的不同内容。不同发布者的同内容文件拥有各自的记录。

支持 `versioned` 的来源通过 `v` 参数校验文件版本。正在重新检查源文件时返回 409，原件已删除或待确认替换时返回 410，摘要不一致时返回 412。接收端区分暂时离线和明确撤销，避免把旧版本的断点接到新内容上。

- 桌面端按文件调度。单个大文件最多并行读取 4 个范围，每段最多 2 MiB。连续数据按顺序写入 `.part`，暂停后可从已落盘的前缀继续。
- 网页下载器按分片记录进度，重试时只补缺失部分。浏览器原生的链接保存功能不经过这套逻辑。
- 两端内置下载器都会检查区间、长度和整份文件的 SHA-256。支持版本检查的来源还会在提交前收到 HEAD 请求。
- 桌面端通过文件监听和定期检查维护下载记录。发现大小、时间或文件身份变化时，后台会复核本地副本。重新下载时会保留已修改的文件。

## 预览与访问节点

文件传输和预览窗口的生命周期不同。一条短便签可能在窗口出现前就传完。远程预览另外打开 `/view` 响应流，服务端每秒发送一个换行符以检测断开。关闭预览会取消连接。连接中断时，客户端可单独重试，无须再下载文件内容。

每个桌面进程和浏览器标签页各生成一个临时 `node` 标识，用于文件请求、预览连接和直连协商。它独立于发布凭据，不参与授权。`Relay` 在每个文件下按来源 IP、客户端类型和标识合并请求，记录各端口。旧客户端没有有效标识时使用来源端口。一个节点的多段并行请求可共用一行，同一个 HTTP/2 连接上的多个标签页也能分别计数。

最后一个连接结束后保留约 1.4 秒，减少相邻分片造成的闪动。文件换版、撤销或会话结束会清除相应记录。普通 HEAD、本地预览和打开已下载副本不会建立远程预览连接。

桌面列表和预览共用 `Controller::readersChanged` 更新的数据。网页发布者通过自己的 WebSocket 和清单取得详情，按相同规则合并直连记录。LAN 清单和持久化记录中不包含访问节点详情。

### 内容处理

- 长文本先读取首段，再预读相邻段。表格解析和代码着色规则由两端共用的 [structured-preview.js](../src/web/structured-preview.js) 提供。桌面编辑器提交时重新检查磁盘版本，使用 `QSaveFile` 写回。
- 标记文档按静态内容渲染。桌面端在后台绘制可见区域，网页端使用 Worker 和沙箱页面。复杂内容可退回纯文本。
- PDF 按页渲染，渐进式 JPEG 可先显示低清画面。音视频按需读取。Windows 上可用的 D3D11 设备支持共享视频纹理，其他情况使用通用帧传递路径。

## 数据字段的边界

同一份文件的公开清单由 `manifestFile()` 生成，调用方再补充主机、归属和访问地址。接收端仍由 `parseManifest()` 校验外部输入。桌面列表使用 `displayFile()`，路径、缩略图和任务进度只在需要它们的视图添加。

下载完成后，`DownloadHistory` 根据本地文件创建 `DownloadRecord`，同时管理监听和后台检查。`settings()` 只写入需要保留的字段，`restore()` 兼容旧记录。便签摘录在恢复时从本地副本读取。增加文件属性时，分别检查公开清单、接收端校验、界面字段和重启恢复。

## 本地数据

| 内容 | 保存位置和保留方式 |
| --- | --- |
| 设置、分享路径、下载记录 | Qt 用户级 INI。Windows 通常在 `%APPDATA%\Riwo\RiwoDrop.ini`，Linux 在 `$XDG_CONFIG_HOME/Riwo/RiwoDrop.ini`，未设置时使用 `~/.config/Riwo/RiwoDrop.ini` |
| 便签 | `QStandardPaths::AppLocalDataLocation` 下的 `notes/`，取消分享后保留 |
| 断点文件 | 目标目录中的 `.riwo-<SHA256>.part`，按内容区分 |
| 网页身份、文件副本与下载分片 | 同源 localStorage 和 IndexedDB，受浏览器存储策略及配额限制 |
| 分享链接密钥、访问节点详情、最近 200 条事件 | 仅保留在运行中的进程里 |
