import QtQuick

AppButton {
    id: option
    background: Rectangle {
        radius: 9
        color: option.checked ? Theme.tint : "transparent"
        border.color: option.visualFocus ? Theme.focus : "transparent"
        HoverFill {
            objectName: option.objectName+"Highlight"
            anchors.margins: 1
            active: option.enabled && (option.hovered || option.down)
        }
    }
}
