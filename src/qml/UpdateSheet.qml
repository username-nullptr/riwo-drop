import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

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
    signal installRequested()
    function status() {
        switch (phase) {
        case "checking": return qsTr("正在检查更新…")
        case "current": return qsTr("已是最新版本")
        case "checkFailed": return qsTr("未能获取发行版，请稍后重试。")
        case "manual": return qsTr("缺少适用的更新包或校验文件，请查看发行页。")
        case "downloadFailed": return qsTr("下载或校验失败，未安装更新。")
        case "prepareFailed": return qsTr("无法准备安装，请查看发行页。")
        case "downloading": return qsTr("正在下载并校验…") + (info.percent<0 ? "" : "  "+info.percent+"%")
        case "preparing": return qsTr("正在解压…")
        case "ready":
            if (blocked) return qsTr("请先暂停下载再安装。")
            return (bridge.session.running ? qsTr("安装时将自动停止分享。")+" " : "")
                + (info.portable ? qsTr("安装后将重新启动 Riwo Drop。") : qsTr("将退出 Riwo Drop 并打开安装包。"))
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
                text: "Riwo Drop  v"+bridge.versions.app+"   ·   "+sheet.info.source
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
            Layout.preferredHeight: Math.min(220,notes.implicitHeight+32)
            color: Theme.field
            DesktopScrollView {
                objectName: "updateNotesScroll"
                anchors.fill: parent; anchors.margins: 14
                UiText {
                    id: notes
                    width: sheet.availableWidth-44
                    text: sheet.info.notes; wrapMode: Text.Wrap
                    lineHeight: 1.25; color: Theme.text
                }
            }
        }
        UiText {
            objectName: "updateStatus"
            Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text
            visible: !!text; text: sheet.status()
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
                objectName: "updateAction"
                visible: !sheet.busy && sheet.phase!=="manual" && sheet.phase!=="current"
                enabled: !sheet.ready || !sheet.blocked
                kind: "primary"
                text: sheet.ready ? qsTr("退出并安装") : sheet.info.version ? qsTr("下载更新") : qsTranslate("TopBar","检查更新")
                onClicked: {
                    if (sheet.ready) sheet.installRequested()
                    else if (sheet.info.version) updater.download()
                    else updater.check()
                }
            }
        }
    }
}
