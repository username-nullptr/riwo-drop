import QtQuick
import "../controls"

Item {
    id: hero
    objectName: "banner"
    implicitHeight: 88
    readonly property bool compact: width<640
    required property bool dragging
    signal choose()
    signal writeNote()
    signal captureRequested()
    Image {
        anchors.fill: parent
        readonly property int artWidth: Math.max(1,Math.round(hero.width-controls.x-controls.implicitWidth))
        source: "image://art/banner/"+Theme.mode+"/"+artWidth
        sourceSize: Qt.size(Math.max(1,width),Math.max(1,height))
        cache: false
        fillMode: Image.PreserveAspectFit
    }
    Rectangle {
        anchors.fill: parent
        color: Qt.alpha(Theme.focus,.10); radius: 18; border.width: 3; border.color: Theme.focus
        opacity: hero.dragging ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic } }
    }
    Row {
        id: controls
        anchors { left: parent.left; leftMargin: hero.compact ? 16 : 22; verticalCenter: parent.verticalCenter }
        spacing: 8
        component HeroButton: AppButton {
            // Keep long translated labels at full size while leaving room for the artwork.
            implicitWidth: fullWidth - (hero.compact ? 8 : 0)
            textSize: hero.compact ? 13 : 14
            height: 38
        }
        HeroButton {
            objectName: "choose"
            text: qsTr("选择文件"); glyph: hero.compact ? "" : "Plus"; kind: "primary"; tip: text+"  Ctrl+O"
            onClicked: hero.choose()
        }
        HeroButton {
            objectName: "note"
            text: qsTr("文字便签"); glyph: hero.compact ? "" : "Note"; kind: "note"; tip: text+"  Ctrl+N"
            onClicked: hero.writeNote()
        }
        HeroButton {
            objectName: "captureScreen"
            text: qsTr("截图"); glyph: hero.compact ? "" : "SelectArea"; kind: "note"
            tip: screenshot.available ? text+"  "+screenshot.shortcut : text
            onClicked: hero.captureRequested()
        }
    }
}
