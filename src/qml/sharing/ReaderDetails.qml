import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "../controls"
import "../preview"

Sheet {
    id: readerDetails
    objectName: "readerDetails"
    width: Math.min(480,Overlay.overlay.width-40)
    property string fileId: ""
    property string fileName: ""
    required property var readers
    readonly property var rows: readers[fileId] || []
    function show(file) {
        fileId = file.id
        fileName = file.name
        open()
    }
    ColumnLayout {
        anchors.fill: parent; spacing: 12
        UiText {
            objectName: "readerTitle"
            text: readerDetails.rows.length ? qsTranslate("FilePane","%1 个节点正在访问").arg(readerDetails.rows.length)
                                            : qsTranslate("FilePane","当前没有节点访问")
            Layout.fillWidth: true; wrapMode: Text.Wrap
            font.pixelSize: 18; font.weight: Font.DemiBold
        }
        UiText { text: readerDetails.fileName; Layout.fillWidth: true; elide: Text.ElideMiddle; color: Theme.muted }
        DesktopList {
            objectName: "readerList"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(5,count)*64
            clip: true
            model: readerDetails.rows
            delegate: Column {
                required property var modelData
                width: ListView.view.width; height: 64; spacing: 5
                Rectangle { height: 1; width: parent.width; color: Theme.line }
                UiText {
                    width: parent.width; elide: Text.ElideRight
                    text: modelData.ip + (modelData.ports?.length ? ":"+modelData.ports.join(", ") : "")
                    font.weight: Font.DemiBold; color: Theme.accent
                }
                UiText {
                    font.pixelSize: 12; color: Theme.muted
                    text: [modelData.client==="app" ? qsTranslate("FilePane","桌面端") : qsTranslate("FilePane","网页端"),
                           modelData.mode==="play" ? qsTranslate("FilePane","播放") : modelData.mode==="preview" ? qsTranslate("FilePane","预览") : qsTranslate("FilePane","下载"),
                           modelData.connections ? qsTranslate("FilePane","%1 个连接").arg(modelData.connections) : qsTranslate("FilePane","刚刚访问"),
                           qsTranslate("FilePane","%1 开始").arg(Qt.formatTime(new Date(modelData.since),"hh:mm:ss"))].join("  ·  ")
                }
            }
        }
        UiText {
            text: qsTranslate("FilePane","桌面客户端和每个网页标签页各算一个节点。同一节点的多个端口合并显示。")
            font.pixelSize: 12; color: Theme.muted; wrapMode: Text.Wrap; Layout.fillWidth: true
        }
        AppButton { objectName: "closeReaders"; text: qsTranslate("FilePane","关闭"); kind: "border"; Layout.alignment: Qt.AlignRight; onClicked: readerDetails.close() }
    }
}
