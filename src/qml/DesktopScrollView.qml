import QtQuick
import QtQuick.Controls.Basic

ScrollView {
    id: scroll
    clip: true
    contentWidth: availableWidth
    ScrollBar.horizontal: OverlayScrollBar {
        objectName: scroll.objectName+"HBar"
        parent: scroll
        x: scroll.leftPadding; y: scroll.height-height
        width: scroll.availableWidth
    }
    ScrollBar.vertical: OverlayScrollBar {
        objectName: scroll.objectName+"Bar"
        parent: scroll
        x: scroll.width-width; y: scroll.topPadding
        height: scroll.availableHeight
    }
    ScrollInput { parent: scroll; view: scroll.contentItem }
}
