# Riwo Drop

在局域网内收发文件和文字便签。电脑之间可以自动发现分享，手机扫码就能用浏览器收发。接收方可以先看内容，再决定是否下载。

[下载 Windows 或 Linux 版](https://gitee.com/jin-xiaoqiang/riwo-drop/releases) · [GitHub 发行页](https://github.com/username-nullptr/riwo-drop/releases) · [安装说明](docs/usage.md#安装) · [源码版本 0.1.3](CMakeLists.txt)

## 第一次传文件

**先确认电脑连接的所有直连局域网都可信。** 开启分享后，这些网络里的其他 Riwo Drop 桌面端无需配对就能查看和下载文件。选择网页地址只决定手机从哪里访问。默认使用明文 HTTP。

1. 在电脑上拖入文件，或按 `Ctrl+N` 写一条便签。
2. 点击「开始分享」。若提示选择网页地址，选手机能访问的 IPv4 地址。
3. 手机扫码，在「外部分享」里点「下载」。另一台电脑可以直接打开 Riwo Drop 的「外部分享」，无需扫码。
4. 确认接收方已保存文件，点击「停止分享」。只关闭窗口可能会让程序继续在托盘运行。

**从手机发到电脑**时，在扫码打开的网页选择文件，保持网页在前台。电脑上看到文件名后还要点「下载」，等文件出现在「已下载」里再关闭网页。

## 使用指南

| 想做什么 | 从这里开始 |
| --- | --- |
| 选择谁发送、谁接收，了解链接何时失效 | [设备互传](docs/usage.md#设备互传) · [分享范围和有效期](docs/usage.md#分享范围和有效期) |
| 查看谁在访问文件，编辑便签或表格 | [访问节点](docs/usage.md#查看访问节点) · [预览和编辑](docs/usage.md#预览和编辑) |
| 续传、处理重名、保留本地改动 | [下载和管理副本](docs/usage.md#下载和管理副本) |
| 排查发现、扫码、播放或更新问题 | [常见问题](docs/troubleshooting.md) |

## 开发与发布

桌面端使用 C++20 和 Qt 6。Riwo 提供网络服务，网页客户端随程序一起构建。

[搭建开发环境](docs/development.md) · [理解数据流](docs/architecture.md) · [运行测试](docs/testing.md) · [打包与发布](docs/packaging.md)
