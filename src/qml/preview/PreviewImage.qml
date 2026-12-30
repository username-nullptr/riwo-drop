import QtQuick
import QtQuick.Controls.Basic
import "../controls"

Flickable {
    id: canvas
    required property url imageSource
    required property bool touchInput
    clip: true
    objectName: "imageCanvas"
    // Zero tracks the viewport. Manual zoom uses the decoded image's pixels.
    property real zoom: 0
    readonly property real fit: picture.status===Image.Ready ?
        Math.min(width/picture.sourceSize.width,height/picture.sourceSize.height) : 1
    readonly property real factor: zoom || fit
    readonly property bool wide: contentWidth>width
    readonly property bool tall: contentHeight>height
    contentWidth: Math.max(width,picture.width)
    contentHeight: Math.max(height,picture.height)
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.AutoFlickIfNeeded

    function zoomAt(value,x,y) {
        if (picture.status!==Image.Ready) return
        cancelFlick()
        // Account for the empty margins when only one axis overflows.
        const u = (contentX+x-picture.x)/picture.width
        const v = (contentY+y-picture.y)/picture.height
        zoom = value
        contentX = Math.max(0,Math.min(contentWidth-width,u*picture.width-x))
        contentY = Math.max(0,Math.min(contentHeight-height,v*picture.height-y))
    }
    function step(steps,x=width/2,y=height/2) {
        const next = factor*Math.pow(1.2,steps)
        zoomAt(Math.max(Math.min(.1,fit),Math.min(Math.max(16,fit*8),next)),x,y)
    }
    function toggleFit() { zoomAt(zoom ? 0 : 1,width/2,height/2) }
    ScrollInput {
        id: input
        view: canvas
        zoomEnabled: true
        onZoom: (steps,x,y) => canvas.step(steps,x,y)
    }
    ScrollBar.horizontal: OverlayScrollBar { objectName: "imageHBar" }
    ScrollBar.vertical: OverlayScrollBar { objectName: "imageVBar" }
    Image {
        id: picture
        objectName: "previewImage"
        anchors.centerIn: parent
        source: canvas.imageSource
        cache: false
        width: Math.max(1,Math.round(sourceSize.width*canvas.factor))
        height: Math.max(1,Math.round(sourceSize.height*canvas.factor))
        fillMode: Image.PreserveAspectFit
        HoverHandler {
            cursorShape: pan.active || canvas.dragging ? Qt.ClosedHandCursor :
                canvas.wide || canvas.tall ? Qt.OpenHandCursor : Qt.ArrowCursor
        }
        DragHandler {
            id: pan
            target: null
            enabled: !canvas.touchInput && (canvas.wide || canvas.tall)
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad | PointerDevice.Stylus
            acceptedButtons: Qt.LeftButton
            onTranslationChanged: delta => input.pan(delta.x,delta.y)
        }
        TapHandler { onDoubleTapped: canvas.toggleFit() }
    }
}
