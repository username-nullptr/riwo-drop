import QtQuick

Transition {
    ParallelAnimation {
        NumberAnimation { property: "opacity"; from: .15; to: 1; duration: Theme.ms; easing.type: Easing.OutCubic }
        NumberAnimation { property: "scale"; from: .9; to: 1; duration: Theme.ms; easing.type: Easing.OutCubic }
    }
}
