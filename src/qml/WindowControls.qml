import QtQuick
import QtQuick.Controls.Basic

Row {
    id: buttons
    required property Window host
    readonly property bool maximized: host.visibility === Window.Maximized
    signal minimizeRequested()
    signal toggleMaximized()
    spacing: 2
    component CaptionButton: AbstractButton {
        id: button
        property bool danger: false
        readonly property color ink: danger && hovered ? "white" : hovered ? Theme.ink : Theme.text
        width: 38; height: 34
        hoverEnabled: true
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        Accessible.name: text
        ToolTip.visible: hovered && !down
        ToolTip.text: text
        ToolTip.delay: 550
        background: Rectangle {
            radius: 7
            color: button.hovered || button.down ? (button.danger ? "#ce344b" : Theme.hover) : "transparent"
            border.color: button.visualFocus ? Theme.focus : "transparent"
        }
    }
    CaptionButton {
        id: minimize
        objectName: "minimizeWindow"
        text: qsTr("最小化")
        onClicked: buttons.minimizeRequested()
        contentItem: Item {
            Rectangle { anchors.centerIn: parent; width: 12; height: 1; color: minimize.ink }
        }
    }
    CaptionButton {
        id: maximize
        objectName: "maximizeWindow"
        text: buttons.maximized ? qsTr("还原") : qsTr("最大化")
        onClicked: buttons.toggleMaximized()
        contentItem: Item {
            Item {
                anchors.centerIn: parent; width: 12; height: 12
                Rectangle {
                    visible: buttons.maximized
                    x: 3; width: 9; height: 9; radius: 1
                    color: "transparent"; border.color: maximize.ink
                }
                Rectangle {
                    anchors.bottom: parent.bottom
                    width: buttons.maximized ? 9 : 12; height: width; radius: 1
                    color: maximize.hovered ? Theme.hover : Theme.panel
                    border.color: maximize.ink
                }
            }
        }
    }
    CaptionButton {
        id: quit
        objectName: "closeWindow"
        danger: true
        text: qsTr("关闭")
        onClicked: buttons.host.close()
        contentItem: Item {
            Repeater {
                model: [45,-45]
                Rectangle {
                    required property int modelData
                    anchors.centerIn: parent
                    width: 15; height: 1; rotation: modelData; antialiasing: true
                    color: quit.ink
                }
            }
        }
    }
}
