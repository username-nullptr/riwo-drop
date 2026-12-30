import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ComboBox {
    id: control
    property string glyph
    property string optionPrefix: objectName + "_"
    property string listPrefix: objectName
    property int menuWidth: width
    property var label: index => textAt(index)
    implicitHeight: 44
    leftPadding: 14; rightPadding: 40
    displayText: label(currentIndex)
    hoverEnabled: true
    Theme.ButtonCursor {}
    background: Rectangle {
        radius: 10; color: Theme.field
        border.color: control.visualFocus || control.down ? Theme.focus :
                      control.hovered ? Theme.border : Theme.line
        Behavior on border.color { Theme.Blend {} }
    }
    contentItem: RowLayout {
        spacing: 10
        Glyph {
            visible: !!control.glyph
            name: control.glyph; tint: Theme.activeIcon
            Layout.preferredWidth: 20; Layout.preferredHeight: 20
        }
        UiText {
            Layout.fillWidth: true
            text: control.displayText
            color: Theme.text; font.pixelSize: 15; font.weight: Font.Medium
            elide: Text.ElideRight
        }
    }
    indicator: Glyph {
        anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
        name: "Chevron"; tint: Theme.activeIcon
        rotation: control.down ? 180 : 0
        Behavior on rotation { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic } }
    }
    popup: ListPopup {
        id: menu
        objectName: control.listPrefix + "Popup"
        // Let ComboBox handle keyboard navigation and commit the highlighted row.
        focus: false
        // The modal overlay intercepts clicks on the field as well as the background.
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        width: control.menuWidth
        property point anchorPoint
        readonly property real above: anchorPoint.y - 24
        readonly property real below: (control.Window.height || 0) - anchorPoint.y - control.height - 24
        readonly property int rows: Math.max(1,Math.min(control.count,8,Math.floor((Math.max(above,below)-2*padding)/42)))
        height: rows*42 + 2*padding
        arrowBelow: below < height && above > below
        transformOrigin: arrowBelow ? Item.Bottom : Item.Top
        x: Math.max(12-anchorPoint.x, Math.min((control.width-width)/2,
                    control.Window.width-anchorPoint.x-width-12))
        y: arrowBelow ? -height-12 : control.height+12
        arrowX: control.width/2-x
        function showSelection() {
            if (!visible || control.currentIndex<0) return
            const first = Math.max(0,Math.min(control.count-rows,control.currentIndex-Math.floor((rows-1)/2)))
            contentItem.positionViewAtIndex(first,ListView.Beginning)
        }
        onAboutToShow: {
            // The toolbar can move between captures without resizing the field.
            anchorPoint = control.mapToItem(null,0,0)
            Qt.callLater(showSelection)
        }
        onOpened: Qt.callLater(showSelection)
        contentItem: DesktopList {
            objectName: control.listPrefix + "List"
            clip: true
            model: control.delegateModel
            currentIndex: control.highlightedIndex
            highlightMoveDuration: 0
        }
    }
    delegate: ItemDelegate {
        id: option
        required property int index
        objectName: control.optionPrefix + control.valueAt(index)
        width: ListView.view.width - 12; height: 42
        horizontalPadding: 14
        text: control.label(index)
        highlighted: control.highlightedIndex===index
        hoverEnabled: true
        readonly property bool selected: control.currentIndex===index
        Accessible.role: Accessible.RadioButton
        Accessible.checked: selected
        Theme.ButtonCursor {}
        background: Rectangle {
            radius: 9
            color: option.selected ? Theme.tint : "transparent"
            HoverFill { active: (option.hovered || option.highlighted) && !option.selected; color: Theme.hover }
        }
        contentItem: RowLayout {
            UiText {
                Layout.fillWidth: true
                text: option.text; elide: Text.ElideRight; font.pixelSize: 15
                color: option.selected ? Theme.accent : Theme.ink
                font.weight: option.selected ? Font.DemiBold : Font.Normal
            }
            Glyph {
                visible: option.selected
                name: "Check"; tint: Theme.activeIcon
                Layout.preferredWidth: 18; Layout.preferredHeight: 18
            }
        }
    }
}
