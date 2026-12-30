import QtQuick
import QtQuick.Layouts
import "controls"

Window {
    id: root
    title: Qt.application.displayName
    flags: Qt.Dialog | Qt.FramelessWindowHint
    modality: Qt.ApplicationModal
    color: "transparent"
    width: Math.min(448, Screen.desktopAvailableWidth)
    height: content.implicitHeight + 48
    visible: true

    Card {
        anchors.fill: parent
        radius: Theme.windowRadius
        border.color: root.active ? Theme.border : Theme.line
        Keys.onEscapePressed: root.close()
        Keys.onReturnPressed: root.close()
        Keys.onEnterPressed: root.close()

        ColumnLayout {
            id: content
            anchors.fill: parent
            anchors.margins: 24
            spacing: 18
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    DragHandler { target: null; onActiveChanged: if (active) root.startSystemMove() }
                    Image {
                        source: "image://art/logo/"+Theme.mode
                        Layout.preferredWidth: 32; Layout.preferredHeight: 32
                    }
                    UiText {
                        objectName: "startupHeading"
                        Layout.fillWidth: true
                        text: qsTr("Riwo Drop 已在运行")
                        font.pixelSize: 19; font.bold: true
                        wrapMode: Text.Wrap
                    }
                }
                AppButton {
                    objectName: "closeStartup"
                    glyph: "Close"; tip: qsTranslate("Main","关闭")
                    onClicked: root.close()
                }
            }
            UiText {
                objectName: "startupMessage"
                Layout.fillWidth: true
                text: qsTr("请切换到已有窗口，或从系统托盘打开。")
                wrapMode: Text.Wrap; lineHeight: 1.25; color: Theme.text
            }
            AppButton {
                objectName: "confirm"
                Layout.alignment: Qt.AlignRight
                Layout.minimumWidth: 88
                focus: true
                kind: "primary"; text: qsTranslate("Main","确定")
                onClicked: root.close()
            }
        }
    }
}
