import QtQuick
import QtQuick.Controls.Basic

Popup {
    id: popup
    property real arrowX: width/2
    property bool arrowBelow: false
    modal: true
    focus: true
    padding: 7
    transformOrigin: Item.TopRight
    background: MenuSurface { arrowX: popup.arrowX; arrowBelow: popup.arrowBelow }
    Overlay.modal: MenuSurface.Shade {}
    enter: MenuEnter {}
    exit: MenuExit {}
}
