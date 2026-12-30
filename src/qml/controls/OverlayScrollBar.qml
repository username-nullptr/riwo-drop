import QtQuick
import QtQuick.Controls.Basic

ScrollBar {
    id: bar
    z: 3
    visible: policy !== ScrollBar.AlwaysOff && size < 1
    hoverEnabled: enabled
    minimumSize: Theme.minimumThumb(bar)
    padding: 4
    // Keep the hit area available at zero opacity. Wheel deltas also move
    // the viewport directly, without putting the Flickable into motion.
    readonly property bool revealed: enabled && (active || hovered || pressed || linger.running)
    opacity: revealed ? 1 : 0
    onPositionChanged: if (visible) linger.restart()
    onActiveChanged: if (visible && !active) linger.restart()
    onVisibleChanged: if (!visible) linger.stop()
    Timer { id: linger; interval: 800 }
    Behavior on opacity {
        enabled: bar.enabled
        NumberAnimation { duration: bar.revealed ? 140 : 220; easing.type: Easing.OutCubic }
    }
    contentItem: Rectangle {
        implicitWidth: 6; implicitHeight: 6
        radius: 3
        color: bar.pressed ? Theme.focus : bar.hovered ? Theme.accent : Theme.muted
        opacity: bar.pressed || bar.hovered ? 1 : .72
    }
}
