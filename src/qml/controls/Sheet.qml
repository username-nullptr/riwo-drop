import QtQuick
import QtQuick.Controls.Basic

Popup {
    anchors.centerIn: Overlay.overlay
    width: 500
    padding: 24
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    background: Card {}
    Overlay.modal: Rectangle {
        radius: ApplicationWindow.window ? ApplicationWindow.window.cornerRadius : 0
        color: "#75080819"
    }
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: .955; to: 1; duration: Theme.ms; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms; easing.type: Easing.OutCubic }
    }
}
