pragma Singleton
import QtQuick

QtObject {
    component ButtonCursor: HoverHandler {
        enabled: !!parent && parent.enabled
        cursorShape: Qt.PointingHandCursor
    }
    readonly property int ms: 300
    readonly property int fadeInMs: ms * .6
    readonly property int windowRadius: 16
    function minimumThumb(bar) {
        const track = bar.horizontal ? bar.availableWidth : bar.availableHeight
        return 24 / Math.max(24,track)
    }
    readonly property string mode: bridge.theme
    readonly property var palettes: bridge.palettes
    readonly property bool dark: target.dark
    readonly property string font: Qt.platform.os !== "windows" ? Qt.application.font.family :
        ({"zh_CN":"Microsoft YaHei UI","zh_TW":"Microsoft JhengHei UI",
          "ko":"Malgun Gothic","ja":"Yu Gothic UI"}[bridge.effectiveLanguage] || "Segoe UI")
    // Controls with their own color Behavior must bind to the final palette.
    // An animated target would restart their transition on every frame.
    readonly property var target: palettes[mode]
    property color base: target.base
    property color panel: target.panel
    property color field: target.field
    property color line: target.line
    property color border: target.border
    property color tint: target.tint
    property color hover: target.hover
    readonly property color ink: target.ink
    readonly property color text: target.text
    readonly property color muted: target.muted
    readonly property color accent: target.accent
    readonly property color focus: target.focus
    readonly property color brand: target.brand
    readonly property color errorText: dark ? "#ffb8ac" : "#98243b"
    readonly property color errorPanel: dark ? "#46232b" : "#fff0ed"
    readonly property color errorBorder: dark ? "#c36c70" : "#dc8490"
    readonly property color icon: muted
    readonly property color activeIcon: accent
    component Blend: ColorAnimation { duration: Theme.ms; easing.type: Easing.OutCubic }
    component FadeThrough: Behavior {
        id: change
        readonly property Item item: targetProperty.object
        SequentialAnimation {
            NumberAnimation {
                target: change.item; property: "opacity"; to: 0
                duration: Theme.ms - Theme.fadeInMs; easing.type: Easing.InQuad
            }
            PropertyAction {}
            NumberAnimation {
                target: change.item; property: "opacity"; to: 1
                duration: Theme.fadeInMs; easing.type: Easing.OutQuad
            }
        }
    }
    Behavior on base { Blend {} }
    Behavior on panel { Blend {} }
    Behavior on field { Blend {} }
    Behavior on line { Blend {} }
    Behavior on border { Blend {} }
    Behavior on tint { Blend {} }
    Behavior on hover { Blend {} }
}
