import QtQuick
import QtQuick.Layouts

AppButton {
    required property int count
    visible: count>0
    glyph: "Nodes"
    text: String(count)
    tip: qsTranslate("FilePane","%1 个节点正在访问").arg(count)
    Accessible.name: tip
    ink: iconTint
    hoverFill: "transparent"
    textSize: 13
    // Keep the icon and count centered on fixed columns as counts change.
    labelWidth: 20
    implicitWidth: 62
    implicitHeight: 32
    Layout.minimumWidth: implicitWidth
    Layout.maximumWidth: implicitWidth
}
