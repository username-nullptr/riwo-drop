import QtQuick
import QtQuick.Controls.Basic
import "../controls"

TableView {
    id: cells
    objectName: "previewTable"
    required property bool editable
    required property bool touchInput
    signal cellEdited(int row, int column, string value)
    clip: true
    reuseItems: false
    ScrollInput { view: cells }
    property int selectedRow: -1
    property int selectedColumn: -1
    onVisibleChanged: if (!visible) selectedRow = selectedColumn = -1
    boundsBehavior: Flickable.StopAtBounds
    columnSpacing: 1; rowSpacing: 1
    columnWidthProvider: column => Math.max(156,Math.floor((width-columns+1)/Math.max(1,columns)))
    onWidthChanged: if (visible) forceLayout()
    ScrollBar.vertical: OverlayScrollBar { objectName: "tableVBar" }
    ScrollBar.horizontal: OverlayScrollBar { objectName: "tableHBar" }
    delegate: TextArea {
        id: cell
        required property int row
        required property int column
        required property string display
        objectName: "previewCell"+row+"_"+column
        implicitHeight: Math.max(42,contentHeight+20)
        text: display
        color: row===0 ? Theme.accent : Theme.text
        font.pixelSize: 14
        font.weight: row===0 ? Font.DemiBold : Font.Normal
        readonly property bool selected: row===cells.selectedRow && column===cells.selectedColumn
        property bool editingCell: false
        selectByMouse: editingCell; activeFocusOnTab: true
        textFormat: TextEdit.PlainText; wrapMode: TextEdit.Wrap
        padding: 10
        selectionColor: Theme.brand; selectedTextColor: "white"
        readOnly: !editingCell || !cells.editable
        onActiveFocusChanged: {
            if (activeFocus) {
                cells.selectedRow = row
                cells.selectedColumn = column
            } else finishEdit()
        }
        function beginEdit(position) {
            if (!cells.editable) return
            forceActiveFocus()
            editingCell = true
            cursorPosition = position
            if (cells.touchInput) Qt.inputMethod.show()
        }
        function finishEdit() {
            if (!editingCell) return
            deselect()
            editingCell = false
        }
        MouseArea {
            anchors.fill: parent
            enabled: !cell.editingCell
            cursorShape: Qt.ArrowCursor
            onClicked: cell.forceActiveFocus()
            onDoubleClicked: mouse => cell.beginEdit(cell.positionAt(mouse.x,mouse.y))
        }
        Keys.onPressed: event => {
            if (inputMethodComposing) return
            if (!editingCell && event.key===Qt.Key_F2) {
                beginEdit(length)
                event.accepted = true
            } else if (event.key===Qt.Key_Return || event.key===Qt.Key_Enter) {
                event.accepted = true
                if (readOnly) return
                if (event.modifiers & Qt.AltModifier) {
                    const at = selectionStart
                    remove(at,selectionEnd)
                    insert(at,"\n")
                    cursorPosition = at+1
                } else finishEdit()
            }
        }
        background: Rectangle {
            color: cell.editingCell ? Theme.field : cell.selected || cell.row===0 ? Theme.tint : Theme.panel
            border.width: cell.selected ? 2 : 0
            border.color: cell.editingCell ? Theme.focus : Theme.accent
            radius: 3
        }
        onTextChanged: if (activeFocus && !readOnly) cells.cellEdited(row,column,text)
        onImplicitHeightChanged: if (activeFocus) Qt.callLater(cells.forceLayout)
    }
}
