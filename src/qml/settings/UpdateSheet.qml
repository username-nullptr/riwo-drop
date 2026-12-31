import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "../controls"

Sheet {
    id: sheet
    objectName: "updateSheet"
    width: 562
    readonly property var info: updater.info
    readonly property string phase: info.phase
    readonly property bool checking: phase==="checking"
    readonly property bool fetching: phase==="downloading"
    readonly property bool busy: checking || fetching || phase==="preparing"
    readonly property bool ready: phase==="ready"
    readonly property bool blocked: downloads.progress.busy || downloads.progress.waiting
    readonly property var problems: info.problems || []
    readonly property bool hasProblem: phase==="checkFailed" || phase==="downloadFailed" ||
                                      phase==="prepareFailed" || (ready && problems.length>0)
    readonly property bool error: phase==="manual" || (hasProblem && problems.some(
        p => !["preview","empty","notFound"].includes(p.reason)))
    signal installRequested(bool restart)
    function problemText(reason, detail) {
        const extra = detail ? " · "+detail : ""
        switch (reason) {
        case "preview": return qsTr("仅找到预览版 %1。可在「设置 → 更新」中开启「使用预览版」。").arg(detail)
        case "empty": return qsTr("暂无公开发行版。")
        case "notFound": return qsTr("未找到可访问的发行版。")+" (HTTP 404)"
        case "tag": return qsTr("无法识别版本标签 %1。").arg(detail)
        case "invalid": return qsTr("发行版数据格式错误。")
        case "network": return qsTr("网络连接失败，请检查网络或代理。")+extra
        case "timeout": return qsTr("连接超时，请稍后重试。")
        case "limit": return qsTr("请求过于频繁，请稍后重试。")+" (HTTP "+detail+")"
        case "http": return qsTr("服务器请求失败。")+" (HTTP "+detail+")"
        case "size": return qsTr("下载内容超过大小限制。")
        case "checksum": return qsTr("更新包或校验文件未通过 SHA-256 校验。")
        case "signature": return qsTr("更新签名无效。")
        case "missing": return qsTr("缺少适用的更新包或校验文件，请查看发行页。")
        case "extract": return qsTr("无法解压更新包，请检查文件和磁盘空间。")+extra
        case "busy": return qsTr("请从托盘或菜单退出另一个 Riwo Drop（PID %1），再重试。").arg(detail)
        case "locked": return qsTr("程序仍在运行或正在更新，请稍后重试。")
        case "disk": return qsTranslate("drop::Downloads","无法保存，请检查磁盘空间和目录权限")+extra
        case "start": return qsTr("无法启动安装程序。")+extra
        case "denied": return qsTr("未获得安装权限，更新已取消。")
        case "checkInstalled": return qsTr("新版未通过运行时自检，请重新安装。")+extra
        case "version": return qsTr("安装包版本与发行标签不一致。")+extra
        case "runtime": return qsTr("运行时自检失败，已回滚。")+extra
        case "replace": return qsTr("无法替换文件，请检查文件占用和写入权限。")+extra
        case "restore": return qsTr("回滚失败，请保留备份目录。")+extra
        case "restart": return qsTr("更新已安装，请手动启动 Riwo Drop。")
        default: return qsTr("请退出其他实例，并检查文件占用和安装目录权限。")+extra
        }
    }
    function installFailure(reason, detail) {
        return (reason==="restart" ? "" : qsTr("安装更新失败。")+" ")+problemText(reason,detail)
    }
    function status() {
        if (hasProblem && problems.length)
            return problems.map(p => (p.source ? p.source+" · " : "")+problemText(p.reason,p.detail)).join("\n")
        switch (phase) {
        case "checking": return qsTr("正在检查更新…")
        case "current": return qsTr("已是最新版本")
        case "ahead": return qsTr("当前版本高于已发布的 %1。").arg(info.published)
        case "checkFailed": return qsTr("未能获取发行版，请稍后重试。")
        case "manual": return qsTr("缺少适用的更新包或校验文件，请查看发行页。")
        case "downloadFailed": return qsTr("下载或校验失败，未安装更新。")
        case "prepareFailed": return qsTr("无法准备安装，请查看发行页。")
        case "downloading": return qsTr("正在下载并校验…") + (info.percent<0 ? "" : "  "+info.percent+"%")
        case "preparing": return qsTr("正在解压…")
        case "ready":
            if (blocked) return qsTr("请先暂停下载再安装。")
            return [bridge.session.running ? qsTr("安装期间分享会暂停，下次启动时自动恢复。请重新扫码。") : "",
                    info.portable ? "" : Qt.platform.os==="windows" ?
                        qsTr("将自动覆盖安装。如系统请求权限，请确认。") :
                        qsTr("请按系统提示完成安装。")].filter(Boolean).join(" ")
        default: return ""
        }
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: 18
        RowLayout {
            spacing: 10
            UiText {
                Layout.fillWidth: true
                font.pixelSize: 19; font.bold: true
                text: sheet.info.version ? qsTr("发现新版本 %1").arg(sheet.info.version) : qsTranslate("TopBar","检查更新")
                elide: Text.ElideRight
            }
            AppButton {
                objectName: "closeUpdate"
                glyph: "Close"; tip: qsTranslate("AboutSheet","关闭"); onClicked: sheet.close()
            }
        }
        RowLayout {
            UiText {
                Layout.fillWidth: true; color: Theme.muted
                text: "Riwo Drop  v"+bridge.versions.app
                      + (sheet.hasProblem && sheet.problems.some(p => !!p.source) ? "" : "   ·   "+sheet.info.source)
                      + (sheet.info.preview ? "   ·   "+qsTr("预览版") : "")
                elide: Text.ElideRight
            }
            AppButton {
                visible: !!sheet.info.version
                glyph: "Open"; text: qsTr("发行页"); textSize: 13
                onClicked: Qt.openUrlExternally(sheet.info.page)
            }
        }
        Card {
            visible: !!sheet.info.notes
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(sheet.hasProblem ? 128 : 220,notes.implicitHeight+32)
            color: Theme.field
            DesktopScrollView {
                objectName: "updateNotesScroll"
                contentWidth: Math.max(availableWidth,notes.contentWidth)
                anchors.fill: parent; anchors.margins: 14
                UiText {
                    id: notes
                    objectName: "updateNotes"
                    width: sheet.availableWidth-44
                    readonly property string markdown: sheet.info.notes || ""
                    textFormat: Text.RichText
                    text: markdown ? bridge.renderMarkup(markdown,"markdown",font,Theme.accent) : ""
                    wrapMode: Text.Wrap
                    lineHeight: 1.25; color: Theme.text
                    onLinkActivated: link => { if (/^https?:\/\//i.test(link)) Qt.openUrlExternally(link) }
                    HoverHandler { cursorShape: notes.hoveredLink ? Qt.PointingHandCursor : Qt.ArrowCursor }
                }
            }
        }
        Rectangle {
            visible: sheet.ready
            Layout.fillWidth: true
            implicitHeight: restartHint.implicitHeight + 24
            color: Theme.tint
            radius: 9
            Glyph {
                anchors.left: parent.left; anchors.leftMargin: 14
                anchors.verticalCenter: parent.verticalCenter
                name: "Rotate"; extent: 19; tint: Theme.accent
            }
            UiText {
                id: restartHint
                objectName: "updateRestartHint"
                anchors.left: parent.left; anchors.leftMargin: 42
                anchors.right: parent.right; anchors.rightMargin: 14
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("更新已下载，需要重启 Riwo Drop 才能生效。")
                wrapMode: Text.Wrap
                font.weight: Font.DemiBold
            }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: statusText.implicitHeight + (sheet.error ? 22 : 0)
            visible: !!statusText.text
            color: sheet.error ? Theme.errorPanel : "transparent"
            radius: 9
            border.width: sheet.error ? 1 : 0
            border.color: Theme.errorBorder
            UiText {
                id: statusText
                objectName: "updateStatus"
                anchors.centerIn: parent
                width: parent.width-(sheet.error ? 28 : 0)
                wrapMode: Text.Wrap; lineHeight: 1.25
                color: sheet.error ? Theme.errorText : Theme.text
                text: sheet.status()
            }
        }
        ColumnLayout {
            visible: sheet.fetching
            Layout.fillWidth: true
            spacing: 10
            ProgressBar {
                id: progress
                objectName: "updateProgress"
                Layout.fillWidth: true
                Layout.preferredHeight: 7
                padding: 0
                indeterminate: sheet.info.percent < 0
                value: sheet.info.percent > 0 ? sheet.info.percent / 100 : 0
                Accessible.name: qsTr("正在下载并校验…")
                background: Rectangle { radius: 4; color: Theme.line }
                contentItem: Item {
                    Rectangle {
                        radius: 4; color: Theme.accent
                        width: parent.width * (progress.indeterminate ? .24 : progress.visualPosition)
                        height: parent.height
                        x: progress.indeterminate ? (parent.width-width)*offset : 0
                        property real offset: 0
                        SequentialAnimation on offset {
                            running: progress.visible && progress.indeterminate
                            loops: Animation.Infinite
                            NumberAnimation { to: 1; duration: 850; easing.type: Easing.InOutSine }
                            NumberAnimation { to: 0; duration: 850; easing.type: Easing.InOutSine }
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                UiText {
                    objectName: "updateAmount"
                    Layout.fillWidth: true; color: Theme.muted
                    text: sheet.info.amount || ""
                }
                UiText {
                    objectName: "updateSpeed"
                    color: Theme.accent; font.weight: Font.DemiBold
                    text: sheet.info.speed ? "↓ "+sheet.info.speed : ""
                }
            }
        }
        RowLayout {
            spacing: 10
            AppButton {
                visible: !!sheet.info.version && !sheet.busy && !sheet.ready
                text: qsTr("跳过此版本")
                onClicked: { updater.skip(); sheet.close() }
            }
            Item { Layout.fillWidth: true }
            AppButton {
                visible: !sheet.busy && !sheet.ready && !!sheet.info.version
                glyph: "Rotate"; tip: qsTranslate("TopBar","检查更新")
                onClicked: updater.check()
            }
            AppButton {
                objectName: "cancelUpdate"
                visible: sheet.fetching || sheet.checking
                kind: "border"; text: qsTranslate("Main","取消")
                onClicked: { updater.cancel(); if (!sheet.info.version) sheet.close() }
            }
            AppButton {
                objectName: "restartLater"
                visible: sheet.ready
                kind: "border"; text: qsTr("稍后手动重启")
                onClicked: {
                    sheet.installRequested(false)
                    sheet.close()
                }
            }
            AppButton {
                objectName: "updateAction"
                visible: !sheet.busy && !["manual","current","ahead"].includes(sheet.phase)
                enabled: !sheet.ready || !sheet.blocked
                kind: "primary"
                text: sheet.ready ? qsTr("自动重启") : sheet.info.version ? qsTr("下载更新") : qsTranslate("TopBar","检查更新")
                onClicked: {
                    if (sheet.ready) sheet.installRequested(true)
                    else if (sheet.info.version) updater.download()
                    else updater.check()
                }
            }
        }
    }
}
