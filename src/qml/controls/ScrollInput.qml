import QtQuick

// Leave clicks to the controls below. Only a touchscreen may drive Qt's
// kinetic scrolling. Wheels and mouse pans move by the exact input delta.
MouseArea {
    required property Flickable view
    property bool zoomEnabled: false
    signal zoom(real steps, real x, real y)
    parent: view
    anchors.fill: parent
    z: 2
    acceptedButtons: Qt.NoButton
    // Let the controls under this wheel-only overlay choose the cursor.
    cursorShape: undefined
    Binding { target: view; property: "interactive"; value: bridge.touchInput }
    Connections {
        target: view
        function onInteractiveChanged() {
            if (!view.interactive && view.moving) view.cancelFlick()
        }
    }

    // Inserting or removing ListView rows can shift its origin.
    function bounded(position,origin,range) {
        return Math.max(origin,Math.min(origin+range,position))
    }
    function pan(dx,dy) {
        if (dx && view.contentWidth>view.width)
            view.contentX = bounded(view.contentX-dx,view.originX,view.contentWidth-view.width)
        if (dy && view.contentHeight>view.height)
            view.contentY = bounded(view.contentY-dy,view.originY,view.contentHeight-view.height)
    }
    onWheel: event => {
        event.accepted = true
        if (view.flicking) view.cancelFlick()
        if (event.phase===Qt.ScrollMomentum) return
        if (zoomEnabled && (event.modifiers & Qt.ControlModifier)) {
            const delta = event.angleDelta.y || event.pixelDelta.y
            if (delta) zoom(delta/120,event.x,event.y)
            return
        }
        const pixels = event.pixelDelta
        const angle = event.angleDelta
        const step = Qt.styleHints.wheelScrollLines*24/120
        let dx = pixels.x || angle.x*step
        let dy = pixels.y || angle.y*step
        if (event.modifiers & Qt.AltModifier) {
            dx = dy || dx
            dy = 0
        } else if (!dx && view.contentWidth>view.width &&
            ((event.modifiers & Qt.ShiftModifier) || view.contentHeight<=view.height)) {
            dx = dy
            dy = 0
        }
        pan(dx,dy)
    }
}
