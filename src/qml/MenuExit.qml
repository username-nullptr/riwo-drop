import QtQuick

Transition {
    ParallelAnimation {
        NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms; easing.type: Easing.OutCubic }
        NumberAnimation { property: "scale"; to: .94; duration: Theme.ms; easing.type: Easing.OutCubic }
    }
}
