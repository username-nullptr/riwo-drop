import QtQuick
import "../controls"

Rectangle {
    id: frame
    required property Window host
    visible: host.visibility === Window.Windowed
    color: "transparent"
    border.color: host.active ? Theme.border : Theme.line
    readonly property int grip: 6
    Repeater {
        model: [Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge, Qt.BottomEdge,
                Qt.TopEdge | Qt.LeftEdge, Qt.TopEdge | Qt.RightEdge,
                Qt.BottomEdge | Qt.LeftEdge, Qt.BottomEdge | Qt.RightEdge]
        MouseArea {
            required property int modelData
            readonly property bool vertical: !!(modelData & (Qt.TopEdge | Qt.BottomEdge))
            readonly property bool horizontal: !!(modelData & (Qt.LeftEdge | Qt.RightEdge))
            width: horizontal ? frame.grip * (vertical ? 2 : 1) : frame.width
            height: vertical ? frame.grip * (horizontal ? 2 : 1) : frame.height
            x: modelData & Qt.RightEdge ? frame.width-width : 0
            y: modelData & Qt.BottomEdge ? frame.height-height : 0
            cursorShape: !vertical ? Qt.SizeHorCursor : !horizontal ? Qt.SizeVerCursor :
                modelData === (Qt.TopEdge | Qt.LeftEdge) || modelData === (Qt.BottomEdge | Qt.RightEdge)
                    ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
            onPressed: frame.host.startSystemResize(modelData)
        }
    }
}
