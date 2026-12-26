import QtQuick
import QtQuick.Controls.Basic

ListView {
    id: list
    ScrollInput { view: list }
    keyNavigationEnabled: true
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: OverlayScrollBar { objectName: list.objectName+"Bar" }
}
