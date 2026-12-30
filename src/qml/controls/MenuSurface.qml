import QtQuick
import QtQuick.Controls.Basic

Item {
    id: surface
    property real arrowX: width/2
    property bool arrowBelow: false

    Image {
        // Include the shadow in the image, outside the popup's hit area.
        anchors.fill: parent; anchors.margins: -12
        readonly property int tip: Math.round(Math.max(24, Math.min(surface.width-24, surface.arrowX)) - x)
        source: visible && surface.width>0 && surface.height>0 ?
                "image://art/menu/"+Theme.mode+"/"+Math.round(width)+"/"+Math.round(height)+"/"+
                tip+(surface.arrowBelow ? "/bottom" : "/top") : ""
    }

    component Shade: Rectangle {
        radius: ApplicationWindow.window ? ApplicationWindow.window.cornerRadius : 0
        color: "#40080819"
        Behavior on opacity { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic } }
    }
}
