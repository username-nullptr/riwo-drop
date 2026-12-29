import QtQuick
import QtQuick.Controls.Basic

AbstractButton {
    id: control
    readonly property bool protection: kind==="notice" || kind==="warning" || kind==="danger"
    property string glyph: protection ? "Alert" : ""
    property string tip: ""
    property bool iconOnly: false
    readonly property real fullWidth: label.implicitWidth + (glyph ? glyphSize+5 : 0) + 26
    property string kind: "plain"
    property int glyphSize: 18
    property int textSize: 14
    property int labelWidth: 0
    readonly property bool hot: enabled && hovered
    property color baseFill: protection ? (enabled ? Theme.target[kind+"Fill"] : Theme.target.field) :
        kind==="primary" ? Theme.brand :
        kind==="note" ? (Theme.dark ? Theme.target.hover : Theme.target.panel) :
        kind==="pale" || checked ? Theme.target.tint : "transparent"
    property color hoverFill: protection ? Theme.target[kind+"Hover"] :
        kind==="primary" ? Qt.darker(Theme.brand,1.16) :
        kind==="note" || kind==="pale" || checked ? Qt.alpha(Theme.accent,.09) : Theme.hover
    property int hoverDuration: Theme.ms
    property color ink: protection ? (enabled ? Theme.target[kind+"Ink"] : Theme.muted) :
        kind==="primary" ? "white" :
        kind==="pale" || kind==="note" || checked || hot ? Theme.accent : Theme.text
    property color iconTint: protection ? ink : kind==="primary" ? "white" :
        kind==="pale" || kind==="note" || checked || hot ? Theme.activeIcon : Theme.icon
    hoverEnabled: enabled
    Accessible.name: text || tip
    property bool showHint: false
    onHotChanged: showHint = hot
    onPressed: showHint = false
    ToolTip.visible: hot && showHint && (tip.length>0 || iconOnly)
    ToolTip.text: tip || text
    ToolTip.delay: 450
    padding: 0
    implicitHeight: text ? 36 : 32
    implicitWidth: text && !iconOnly ? contentItem.implicitWidth + 26 : 32
    opacity: enabled || protection ? 1 : 0.46
    scale: enabled && down ? 0.965 : 1
    Behavior on scale {
        enabled: control.enabled
        NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic }
    }
    contentItem: Item {
        implicitWidth: body.implicitWidth
        Row {
            id: body
            anchors.centerIn: parent
            spacing: 5
            Glyph {
                anchors.verticalCenter: parent.verticalCenter
                visible: !!control.glyph
                extent: control.glyphSize
                name: control.glyph
                tint: control.iconTint
            }
            UiText {
                id: label
                visible: !!control.text && !control.iconOnly
                anchors.verticalCenter: parent.verticalCenter
                width: control.labelWidth || implicitWidth
                horizontalAlignment: Text.AlignHCenter
                fontSizeMode: control.labelWidth ? Text.HorizontalFit : Text.FixedSize
                minimumPixelSize: 9
                text: control.text
                color: control.ink
                font.pixelSize: control.textSize
                font.weight: control.protection || control.kind==="primary" || control.kind==="pale" ||
                             control.kind==="note" || control.checked ? Font.DemiBold : Font.Medium
            }
        }
    }
    background: Rectangle {
        radius: 9
        color: control.baseFill
        border.color: control.protection ? (control.enabled ? Theme.target[control.kind+"Border"] : Theme.target.border) :
            control.visualFocus ? Theme.focus :
            control.kind==="border" ? (control.hot ? Theme.focus : Theme.border) : "transparent"
        Behavior on color { enabled: !control.protection; Theme.Blend {} }
        Rectangle {
            visible: control.protection && control.visualFocus
            anchors.fill: parent; anchors.margins: -3
            radius: parent.radius+3
            color: "transparent"; border.width: 2; border.color: Theme.focus
        }
        // Fade one layer over the resting fill. Interpolating RGB and alpha
        // together can flash brighter than either endpoint on dark panels.
        Rectangle {
            visible: control.enabled
            anchors.fill: parent; radius: parent.radius
            anchors.margins: parent.border.color.a > 0 ? 1 : 0
            color: control.hoverFill
            opacity: control.hot ? 1 : 0
            Behavior on opacity {
                enabled: control.enabled
                NumberAnimation { duration: control.hoverDuration; easing.type: Easing.OutCubic }
            }
        }
    }
    Theme.ButtonCursor {}
}
