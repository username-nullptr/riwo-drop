import QtQuick
import QtQuick.Controls.Basic

AbstractButton {
    id: control
    property string description: ""
    implicitWidth: 44
    implicitHeight: Math.max(28,labels.implicitHeight)
    padding: 0
    hoverEnabled: enabled
    // The backing setting determines the state, including after failed writes.
    checkable: false
    Accessible.role: Accessible.CheckBox
    Accessible.name: text
    Accessible.description: description
    Accessible.checked: checked
    HoverHandler { enabled: control.enabled; cursorShape: Qt.PointingHandCursor }
    contentItem: Item {
        Column {
            id: labels
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width
            spacing: 8
            UiText {
                text: control.text
                height: 28
                font.pixelSize: control.description ? 14 : 18
                font.weight: control.description ? Font.DemiBold : Font.Bold
            }
            UiText {
                visible: !!control.description
                width: parent.width
                text: control.description
                wrapMode: Text.Wrap; color: Theme.muted
            }
        }
        UiText {
            objectName: control.objectName + "State"
            anchors { right: track.left; rightMargin: 10; verticalCenter: track.verticalCenter }
            text: control.checked ? qsTr("已开启") : qsTr("已关闭")
            font.weight: Font.DemiBold
            color: control.checked ? Theme.accent : Theme.muted
            Accessible.ignored: true
        }
        Rectangle {
            id: track
            anchors { right: parent.right; rightMargin: 2 }
            y: labels.y + (28-height)/2
            width: 40; height: 22; radius: 11
            border.color: control.checked ? Theme.brand : Theme.muted
            color: control.checked ? Theme.brand : Theme.target.field
            Behavior on color { Theme.Blend {} }
            Rectangle {
                anchors.fill: parent; anchors.margins: -3
                radius: 14; color: "transparent"; border.color: Theme.focus
                visible: control.visualFocus
            }
            Glyph {
                objectName: control.objectName + "Mark"
                anchors { left: parent.left; leftMargin: 4; verticalCenter: parent.verticalCenter }
                name: "Check"; extent: 15; tint: "white"
                visible: control.checked
            }
            Rectangle {
                objectName: control.objectName + "Thumb"
                width: 16; height: 16; radius: 8; y: 3
                color: control.checked ? "white" : Theme.muted
                x: control.checked ? 21 : 3
                Behavior on x { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic } }
            }
        }
    }
}
