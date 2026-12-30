import QtQuick
import QtQuick.Controls.Basic
import "../controls"

Item {
    id: root
    required property var picture
    required property size original
    required property rect workArea
    property real zoom: 1
    readonly property int inset: 28
    readonly property int footer: closeButton.height+closeButton.anchors.topMargin
    function resizeTo(factor) {
        const imageX = picture.x+surface.x
        zoom = factor
        picture.width = surface.x+surface.width+inset
        picture.height = inset+surface.height+footer
        picture.x = Math.min(imageX-surface.x,workArea.right-picture.width)
        picture.y = Math.min(picture.y,workArea.bottom-picture.height)
    }
    Component.onCompleted: {
        // Keep the image at the capture origin when the frame fits on screen.
        picture.x -= surface.x
        picture.y -= surface.y
        resizeTo(Math.min(1,(workArea.width-2*inset)/original.width,(workArea.height-inset-footer)/original.height))
        picture.x = Math.max(workArea.left,picture.x)
        picture.y = Math.max(workArea.top,picture.y)
    }
    // Stretch only the straight edges so the blur stays constant at any zoom.
    BorderImage {
        anchors.fill: surface; anchors.margins: -root.inset
        source: "image://art/pin-shadow/"+Theme.mode+"/"+root.inset
        border { left: root.inset; top: root.inset; right: root.inset; bottom: root.inset }
    }
    Rectangle {
        anchors.fill: surface; anchors.margins: -3
        color: "transparent"; border.color: "#d008101a"
        radius: 3
    }
    Rectangle {
        anchors.fill: surface; anchors.margins: -2
        color: "transparent"
        border.width: 2
        border.color: Theme.dark ? Qt.tint(Theme.ink,Qt.alpha(Theme.focus,.32)) : "white"
        radius: 2
    }
    Item {
        id: surface
        objectName: "pinnedImage"
        x: root.inset+Math.max(0,closeButton.width-width)
        y: root.inset
        width: Math.max(1,Math.round(root.original.width*root.zoom))
        height: Math.max(1,Math.round(root.original.height*root.zoom))
    }
    MouseArea {
        anchors.fill: surface
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        hoverEnabled: true
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        property point anchor
        onPressed: event => {
            if (event.button===Qt.RightButton) {
                actions.x = Math.min(surface.x+event.x,root.width-actions.width)
                actions.y = Math.min(surface.y+event.y,root.height-actions.height)
                actions.open()
            } else anchor = Qt.point(event.x,event.y)
        }
        onPositionChanged: event => {
            if (!(event.buttons & Qt.LeftButton)) return
            root.picture.x += Math.round(event.x-anchor.x)
            root.picture.y += Math.round(event.y-anchor.y)
        }
        onDoubleClicked: event => { if (event.button===Qt.LeftButton) root.picture.close() }
        onWheel: event => {
            const next = Math.max(.15,Math.min(5,root.zoom*Math.pow(1.1,event.angleDelta.y/120)))
            root.picture.x += Math.round(event.x*(1-next/root.zoom))
            root.picture.y += Math.round(event.y*(1-next/root.zoom))
            root.resizeTo(next)
        }
        ToolTip.visible: containsMouse && !pressed && !actions.visible
        ToolTip.delay: 700
        ToolTip.text: qsTranslate("drop::Screenshot","拖动移动，滚轮缩放，右键查看更多操作，双击关闭")
    }
    PictureSaveDialog { sourceWindow: root.picture }
    Shortcut { sequences: [StandardKey.Copy]; onActivated: root.picture.copyImage() }
    Shortcut { sequences: [StandardKey.Save]; onActivated: root.picture.save() }
    AppButton {
        id: closeButton
        objectName: "closePin"
        anchors { top: surface.bottom; topMargin: 10; right: surface.right }
        width: 30; height: 30
        glyph: "Close"; glyphSize: 17
        Accessible.name: qsTranslate("drop::Screenshot","关闭")
        iconTint: hot ? Theme.target.dangerFill : Theme.ink
        kind: "note"
        background: Rectangle {
            radius: 9
            color: closeButton.hot ? Theme.hover : Theme.panel
            border.color: closeButton.hot ? Theme.target.dangerFill : Theme.border
            Behavior on color { Theme.Blend {} }
            Behavior on border.color { Theme.Blend {} }
        }
        onClicked: root.picture.close()
    }
    ListPopup {
        id: actions
        width: Math.min(190,root.width)
        height: Math.min(158,root.height)
        arrowX: -1
        contentItem: DesktopList {
            clip: true
            model: [qsTranslate("drop::Screenshot","复制图片"),qsTranslate("drop::Screenshot","另存为"),
                    "100%",qsTranslate("drop::Screenshot","关闭")]
            delegate: ListOption {
                required property string modelData
                required property int index
                width: ListView.view.width; height: 36; text: modelData
                onClicked: {
                    actions.close()
                    if (index===0) root.picture.copyImage()
                    else if (index===1) root.picture.save()
                    else if (index===2) root.resizeTo(1)
                    else root.picture.close()
                }
            }
        }
    }
}
