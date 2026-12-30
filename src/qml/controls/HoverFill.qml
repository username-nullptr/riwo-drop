import QtQuick

Rectangle {
    id: fill
    required property bool active
    anchors.fill: parent
    radius: 9
    color: Theme.tint
    opacity: 0
    visible: enabled
    // Show feedback on the first event, then ease in the rest. Re-entry during
    // a fade-out must never make a row dimmer.
    onActiveChanged: {
        fade.stop()
        if (!enabled) { opacity = 0; return }
        if (active) opacity = Math.max(.65, opacity)
        fade.to = active ? 1 : 0
        fade.start()
    }
    NumberAnimation {
        id: fade
        target: fill; property: "opacity"
        duration: Theme.ms; easing.type: Easing.OutCubic
    }
}
