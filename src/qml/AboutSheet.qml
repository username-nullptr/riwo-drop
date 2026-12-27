import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Sheet {
    id: sheet
    objectName: "aboutSheet"
    width: 664; height: 592
    property int entry: 0
    property bool reading: false
    property string documentName: ""
    readonly property var version: bridge.versions
    readonly property string qtArchive: "https://download.qt.io/archive/qt/"
        + version.qtBuild.split(".").slice(0,2).join(".") + "/" + version.qtBuild + "/submodules/"
    readonly property var components: [
        { name: "Qt", version: version.qt, license: "LGPL v3", file: "LGPL-3.0-only",
          summary: qsTr("桌面界面与网络通信，动态链接"), url: qtArchive },
        { name: "Riwo", version: version.riwo, license: "MIT", file: "Riwo",
          summary: qsTr("文件传输、实时通知与 SHA-256 校验"), url: "https://gitee.com/jin-xiaoqiang/riwo" },
        { name: "Asio", version: version.asio, license: "Boost 1.0", file: "Asio",
          summary: qsTr("为 Riwo 提供异步网络通信"), url: "https://github.com/chriskohlhoff/asio" },
        { name: "QR Code generator", version: "1.8.0", license: "MIT", file: "Nayuki",
          summary: qsTr("由 Project Nayuki 提供，用于生成分享二维码"), url: "https://www.nayuki.io/page/qr-code-generator-library" }
    ]
    readonly property var current: components[entry]
    property real slide: reading ? 1 : 0
    Behavior on slide { NumberAnimation { duration: Theme.ms; easing.type: Easing.InOutCubic } }
    function read(name) {
        documentName = name
        licenseBody.text = bridge.licenseText(name)
        licenseBody.cursorPosition = 0
        scroll.contentItem.contentY = 0
    }
    function openEntry(index) {
        entry = index
        read(current.file)
        reading = true
        goBack.forceActiveFocus()
    }
    function returnToList() {
        reading = false
        buttons.itemAt(entry).forceActiveFocus()
    }
    onClosed: { reading = false; licenseBody.text = ""; documentName = "" }
    closePolicy: reading ? Popup.NoAutoClose : Popup.CloseOnEscape
    Shortcut { sequence: "Escape"; enabled: sheet.visible && sheet.reading; onActivated: sheet.returnToList() }

    ColumnLayout {
        anchors.fill: parent; spacing: 14
        RowLayout {
            spacing: 10
            AppButton {
                id: goBack
                objectName: "licenseBack"
                visible: sheet.reading; glyph: "Back"; tip: qsTr("返回")
                onClicked: sheet.returnToList()
            }
            UiText {
                Layout.fillWidth: true
                elide: Text.ElideRight
                font.pixelSize: 19; font.bold: true
                text: sheet.reading ? sheet.current.name+"  "+sheet.current.version : qsTr("关于")
            }
            AppButton {
                objectName: "sourceLink"
                visible: sheet.reading; kind: "border"; glyph: "Open"; text: qsTr("项目源码")
                onClicked: Qt.openUrlExternally(sheet.current.url)
            }
            AppButton {
                objectName: "closeAbout"
                glyph: "Close"; tip: qsTr("关闭"); onClicked: sheet.close()
            }
        }
        Item {
            Layout.fillWidth: true; Layout.fillHeight: true; clip: true
            ColumnLayout {
                width: parent.width; height: parent.height
                enabled: !sheet.reading; visible: sheet.slide<1
                x: -width*sheet.slide
                spacing: 16
                RowLayout {
                    Layout.fillWidth: true; spacing: 18
                    Image {
                        source: "image://art/logo/"+Theme.mode
                        Layout.preferredWidth: 70; Layout.preferredHeight: 70
                        fillMode: Image.PreserveAspectFit
                    }
                    ColumnLayout {
                        Layout.fillWidth: true; spacing: 6
                        RowLayout {
                            spacing: 12
                            UiText { text: "Riwo Drop"; font.family: "Segoe UI"; font.pixelSize: 26; font.bold: true }
                            Rectangle {
                                Layout.preferredWidth: appVersion.implicitWidth+20; Layout.preferredHeight: 24
                                radius: 7; color: Theme.tint
                                UiText {
                                    id: appVersion
                                    objectName: "appVersion"
                                    anchors.centerIn: parent; text: "v"+sheet.version.app
                                    font.pixelSize: 13; color: Theme.accent; font.weight: Font.DemiBold
                                }
                            }
                        }
                        UiText {
                            Layout.fillWidth: true
                            text: qsTr("在同一网络内直接分享文件和文字便签。\n电脑可选择文件并断点续传，手机可扫码上传和下载。")
                            color: Theme.text; wrapMode: Text.Wrap; lineHeight: 1.18
                        }
                    }
                }
                AppSwitch {
                    objectName: "automaticUpdates"
                    visible: updater.info.configured
                    Layout.fillWidth: true
                    text: qsTr("自动检查更新")
                    checked: updater.automatic
                    onClicked: updater.automatic = !checked
                }
                UiText {
                    objectName: "noticesTitle"
                    text: qsTr("开源组件与许可")
                    font.pixelSize: 16; font.weight: Font.DemiBold
                }
                Card {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    color: Theme.field; radius: 14
                    Column {
                        id: list
                        anchors.fill: parent; anchors.margins: 7
                        Repeater {
                            id: buttons
                            model: sheet.components
                            delegate: AbstractButton {
                                id: row
                                required property var modelData
                                required property int index
                                objectName: "license"+index
                                width: list.width; height: list.height/buttons.count
                                hoverEnabled: enabled
                                Accessible.name: modelData.name+" "+modelData.version+" "+modelData.license
                                onClicked: sheet.openEntry(index)
                                HoverHandler { enabled: row.enabled; cursorShape: Qt.PointingHandCursor }
                                background: Rectangle {
                                    radius: 9; color: "transparent"
                                    border.color: row.visualFocus ? Theme.focus : "transparent"
                                    HoverFill { anchors.margins: 1; active: row.hovered || row.down }
                                    Rectangle {
                                        visible: row.index>0
                                        anchors { left: parent.left; right: parent.right; margins: 11 }
                                        height: 1; color: Theme.line
                                    }
                                }
                                contentItem: RowLayout {
                                    spacing: 12
                                    ColumnLayout {
                                        Layout.leftMargin: 12; Layout.fillWidth: true; spacing: 4
                                        RowLayout {
                                            spacing: 9
                                            UiText { text: row.modelData.name; font.weight: Font.DemiBold; font.pixelSize: 16 }
                                            UiText { text: row.modelData.version; color: Theme.muted; font.pixelSize: 13 }
                                        }
                                        UiText {
                                            Layout.fillWidth: true
                                            text: row.modelData.summary; wrapMode: Text.Wrap
                                            font.pixelSize: 13; color: Theme.muted
                                        }
                                    }
                                    UiText { text: row.modelData.license; font.pixelSize: 13; color: Theme.accent }
                                    Glyph {
                                        Layout.rightMargin: 10; name: "Chevron"; rotation: -90
                                        Layout.preferredWidth: 17; Layout.preferredHeight: 17
                                    }
                                }
                            }
                        }
                    }
                }
            }
            ColumnLayout {
                width: parent.width; height: parent.height
                x: width*(1-sheet.slide)
                enabled: sheet.reading; visible: sheet.slide>0
                spacing: 12
                UiText {
                    visible: sheet.entry===0
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    font.pixelSize: 13; color: Theme.text; lineHeight: 1.2
                    text: "© 2023 The Qt Company Ltd and other contributors.\n"
                        +qsTr("本应用按 LGPLv3 动态链接 Qt。你可以替换兼容的 Qt 库，并为调试修改后的库进行逆向工程。")
                }
                RowLayout {
                    visible: sheet.entry===0
                    spacing: 8
                    Repeater {
                        model: [["LGPL v3","LGPL-3.0-only"],["GPL v3","GPL-3.0-only"],[qsTr("Qt 第三方声明"),"Qt-ThirdParty"]]
                        delegate: AppButton {
                            required property var modelData
                            objectName: modelData[1]
                            checked: sheet.documentName===modelData[1]
                            text: modelData[0]; textSize: 13
                            onClicked: sheet.read(modelData[1])
                        }
                    }
                }
                Card {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    color: Theme.field; radius: 12
                    DesktopScrollView {
                        id: scroll
                        objectName: "licenseScroll"
                        anchors { fill: parent; margins: 12 }
                        TextArea {
                            id: licenseBody
                            objectName: "licenseBody"
                            readOnly: true; selectByMouse: true
                            wrapMode: TextEdit.Wrap; textFormat: TextEdit.PlainText
                            color: Theme.text; selectionColor: Theme.brand; selectedTextColor: "white"
                            font.family: "Consolas"; font.pixelSize: 13
                            padding: 3; rightPadding: 14; background: null
                        }
                    }
                }
            }
        }
    }
}
