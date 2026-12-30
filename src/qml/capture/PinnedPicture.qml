import QtQuick
import QtQuick.Controls.Basic
import "../controls"

Item {
    id: root
    required property var picture
    required property size original
    required property rect workArea
    property real zoom: 1
    readonly property int footer: closeButton.height+6
    function resizeTo(factor) {
        zoom = factor
        picture.width = Math.max(closeButton.width,surface.width)
        picture.height = surface.height+footer
        picture.x = Math.min(picture.x,workArea.right-picture.width)
        picture.y = Math.min(picture.y,workArea.bottom-picture.height)
    }
    Component.onCompleted: {
        // Only scale down when the image and its controls cannot both fit.
        resizeTo(Math.min(1,workArea.width/original.width,(workArea.height-footer)/original.height))
        picture.x = Math.max(workArea.left,picture.x)
        picture.y = Math.max(workArea.top,picture.y)
    }
    Item {
        id: surface
        objectName: "pinnedImage"
        anchors.right: parent.right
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
                actions.x = Math.min(event.x,width-actions.width)
                actions.y = Math.min(event.y,height-actions.height)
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
        anchors { top: surface.bottom; topMargin: 6; right: surface.right }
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
