import QtQuick

Image {
    property string name
    property color tint: Theme.icon
    property int extent: 19
    source: name ? "image://art/icon/" + name + "/" + String(tint).slice(1) : ""
    width: extent
    height: extent
    sourceSize: Qt.size(48,48)
    fillMode: Image.PreserveAspectFit
    smooth: true
}
