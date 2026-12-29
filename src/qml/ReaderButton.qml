import QtQuick
import QtQuick.Layouts

AppButton {
    required property int count
    visible: count>0
    glyph: "Eye"
    text: String(count)
    tip: qsTranslate("FilePane","%1 个读取端").arg(count)+"\n"+
         qsTranslate("FilePane","查看正在读取此文件的 IP 和连接信息")
    Accessible.name: tip
    kind: "pale"
    textSize: 13
    // Keep the icon and count centered on fixed columns as counts change.
    labelWidth: 20
    implicitWidth: 62
    implicitHeight: 32
    Layout.minimumWidth: implicitWidth
    Layout.maximumWidth: implicitWidth
}
